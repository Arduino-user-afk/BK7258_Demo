/*
 * 本地唤醒词识别任务。
 *
 * 两个任务都固定在 CPU1：
 *   1. mic_task：持续从 ES8311/I2S 读取 PCM，写入 2 秒环形缓冲，避免推理期间丢音频；
 *   2. asr_task：每积累 0.5 秒新音频，取最新 1 秒窗口做推理，过滤 noise 后串口打印。
 *
 * 数据流：
 *   ES8311 MIC -> I2S RX -> 环形缓冲 -> 1 秒窗口 PCM
 *   -> Edge Impulse 模型（MFE + 量化 TFLite） -> 串口打印识别词条。
 */
#include "local_asr.h"

#include <components/log.h>
#include <os/os.h>
#include <string.h>

#include "asr_model.h"
#include "es8311.h"

#define TAG "LOCAL_ASR"

static const uint32_t asr_samples = 16000;      // 1 秒 16kHz 单声道窗口样本数
static const uint32_t asr_hop = 4000;           // 相邻两次推理步进 0.25 秒，提高实时性
static const uint32_t asr_ring_size = 32768;    // 环形缓冲 2 秒，2 的幂便于取模
static const uint32_t asr_ring_mask = asr_ring_size - 1;
static const float s_threshold = 0.60f;         // 置信度阈值，低于该值不打印
static const uint32_t s_cooldown_ms = 1000;     // 识别打印后的全局冷却 1000ms，避免同一句话重复触发

static int16_t s_ring[asr_ring_size];           // 麦克风环形缓冲
static volatile uint32_t s_wr;                  // 已写入样本总数，持续递增
static volatile uint8_t s_mic_ready;            // ES8311 初始化完成标志
static int16_t s_pcm[asr_samples];              // 推理窗口 PCM

/*
 * 判断标签是否为需要识别的 4 个词条之一，用于过滤 noise。
 * label：模型输出的类别名。
 * 返回 true 表示是有效词条，false 表示 noise 或其他标签。
 */
static bool asr_is_word(const char *label)
{
    static const char *const words[] = {"前进", "后退", "左转", "右转"};

    for (uint32_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if (strcmp(label, words[i]) == 0)
            return true;
    }
    return false;
}

/*
 * 清空 I2S RX 环形缓冲中积压的旧音频，避免启动前的声音进入第一帧。
 */
static void asr_drain_rx(void)
{
    for (uint32_t i = 0; i < 64; i++)   // 每次最多丢 64 帧，64 次可覆盖 4096 帧
        es8311_i2s_discard_rx();
}

/*
 * 计算采集窗口的峰值幅度，用于确认麦克风是否有声音输入。
 * 返回 0~32768 的峰值绝对值。
 */
static uint32_t asr_peak(void)
{
    uint32_t peak = 0;

    for (uint32_t i = 0; i < asr_samples; i++) {
        int32_t v = s_pcm[i];
        if (v < 0)
            v = -v;
        if ((uint32_t)v > peak)
            peak = (uint32_t)v;
    }

    return peak;
}

/*
 * 对 s_pcm 执行一次模型推理，打印各类别置信度，识别到有效词条时打印词条。
 * last_time：上一次打印词条的时间，用于全局冷却去重。
 */
static void asr_infer(uint32_t *last_time)
{
    const char *labels[5] = {"", "", "", "", ""};
    float scores[5] = {0};
    uint32_t count;
    uint32_t best = 0;
    uint32_t peak;
    uint32_t now;
    uint32_t t0;

    t0 = rtos_get_time();
    count = asr_model_run(s_pcm, labels, scores, 5);
    now = rtos_get_time();
    if (count == 0) {
        BK_LOGE(TAG, "run_classifier failed, ms=%u\r\n", (uint32_t)(now - t0));
        return;
    }

    for (uint32_t i = 1; i < count; i++) {
        if (scores[i] > scores[best])
            best = i;
    }

    peak = asr_peak();
    BK_LOGI(TAG, "peak=%u ms=%u top=%s(%d) %s=%d %s=%d %s=%d %s=%d %s=%d\r\n",
            peak, (uint32_t)(now - t0), labels[best], (int)(scores[best] * 100.0f),
            labels[0], (int)(scores[0] * 100.0f),
            labels[1], (int)(scores[1] * 100.0f),
            labels[2], (int)(scores[2] * 100.0f),
            labels[3], (int)(scores[3] * 100.0f),
            labels[4], (int)(scores[4] * 100.0f));

    // 噪声样本和低置信度结果不打印
    if (scores[best] < s_threshold || !asr_is_word(labels[best]))
        return;

    now = rtos_get_time();
    if (*last_time != 0 && (uint32_t)(now - *last_time) < s_cooldown_ms)
        return;

    *last_time = now;
    BK_LOGI(TAG, "识别: %s (置信度 %d)\r\n", labels[best], (int)(scores[best] * 100.0f));
}

/*
 * 麦克风采集任务：初始化 ES8311，持续读取 I2S RX 写入环形缓冲。
 * 边读边向 I2S TX 写静音，维持 BK7258 主时钟。
 */
static void mic_task(void *arg)
{
    int16_t tmp[64];
    uint32_t last_time;
    bk_err_t ret;

    (void)arg;

    while ((ret = es8311_init()) != BK_OK) {
        BK_LOGE(TAG, "es8311 init failed, ret=%d, retry...\r\n", ret);
        rtos_delay_milliseconds(2000);
    }
    asr_drain_rx();
    s_mic_ready = 1;
    BK_LOGI(TAG, "es8311 ready\r\n");

    last_time = rtos_get_time();
    while (1) {
        uint32_t frames = es8311_i2s_read_mono(tmp, sizeof(tmp) / sizeof(tmp[0]));

        if (frames > 0) {
            uint32_t wr = s_wr;

            for (uint32_t i = 0; i < frames; i++)
                s_ring[(wr + i) & asr_ring_mask] = tmp[i];
            __sync_synchronize();   // 先写完样本再更新写指针，推理任务才不会读到半包数据
            s_wr = wr + frames;
            last_time = rtos_get_time();
        } else {
            if ((uint32_t)(rtos_get_time() - last_time) > 3000) {
                BK_LOGE(TAG, "i2s rx timeout\r\n");
                last_time = rtos_get_time();
            }
            rtos_delay_milliseconds(2);
        }
        es8311_i2s_write_silence(512);   // 维持 I2S TX 时钟
    }
}

/*
 * 推理任务：等待麦克风就绪，每积累 0.5 秒新音频取最新 1 秒窗口推理。
 * 推理期间采集任务继续填环形缓冲，因此不会漏掉语音。
 */
static void asr_task(void *arg)
{
    uint32_t last_time = 0;
    uint32_t last_wr = 0;
    bool started = false;

    (void)arg;

    asr_model_init();
    while (!s_mic_ready)
        rtos_delay_milliseconds(100);
    BK_LOGI(TAG, "asr task started, heap=%u\r\n", (uint32_t)rtos_get_free_heap_size());

    while (1) {
        uint32_t wr;
        uint32_t avail;
        uint32_t start;

        __sync_synchronize();
        wr = s_wr;
        avail = wr - last_wr;

        if (!started) {
            if (avail < asr_samples) {
                rtos_delay_milliseconds(10);
                continue;
            }
            started = true;
        } else if (avail < asr_hop) {
            rtos_delay_milliseconds(10);
            continue;
        }

        // 拷贝最新 1 秒窗口；环形缓冲 2 秒，拷贝期间不会被采集任务覆盖
        start = wr - asr_samples;
        for (uint32_t i = 0; i < asr_samples; i++)
            s_pcm[i] = s_ring[(start + i) & asr_ring_mask];
        last_wr = wr;

        asr_infer(&last_time);
    }
}

/* 创建麦克风采集任务和推理任务，均固定到 CPU1 */
void local_asr_start(void)
{
    bk_err_t ret;

    // 采集任务优先级高于推理任务，保证每 2ms 能及时取走 I2S RX 数据
    ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY + 1, "asr_mic",
                                   mic_task, 3072, NULL);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "create asr_mic task failed, ret=%d\r\n", ret);
        return;
    }

    ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "asr_task",
                                   asr_task, 12288, NULL);
    if (ret != BK_OK)
        BK_LOGE(TAG, "create asr_task failed, ret=%d\r\n", ret);
}
