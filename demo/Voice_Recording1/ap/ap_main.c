/*
 * Voice_Recording1：ES8311 录音并保存为 16bit WAV 到 SD 卡。
 *
 * 硬件连接：
 *   ES8311 I2C1: P42=SCL, P43=SDA
 *   ES8311 I2S0: P6=SCLK, P7=LRCK, P8=DOUT, P9=DIN（P28=MCLK 可选）
 *   TF 卡 SPI1:  P2=CLK, P3=CS, P4=MOSI, P5=MISO, P15=CD
 *   按键:        P17 上拉输入，按下接 GND
 *
 * 运行流程：
 *   1. 初始化 P17 按键，挂载 SD 卡，创建 /sd0/Edge_Impulse/Audio 目录；
 *   2. 初始化 ES8311 和 I2S，主循环持续清空 RX 并给 TX 补静音维持 I2S 时钟；
 *   3. 按一次 P17 开始录音，串口打印 start；再按一次结束录音并保存 WAV，
 *      串口打印 end，文件名为 /sd0/Edge_Impulse/Audio/rec_0001.wav 递增编号。
 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include <stdbool.h>

#include "key_scan.h"
#include "sd_card_spi.h"
#include "es8311.h"
#include "wav_recorder.h"

#define TAG "VOICE_REC"// 日志标签
#define AUDIO_READ_FRAMES   64      // 单次从 I2S RX 读取的最大帧数（由驱动内部缓冲限制）
#define AUDIO_TX_TOPUP      2048    // 每次尝试补满 2048 帧 TX 静音（约 128ms）

static bool s_audio_ready;          // ES8311 + I2S 是否初始化成功
static bool s_recording;            // 当前是否正在录音
static int16_t s_pcm[AUDIO_READ_FRAMES];  // I2S RX 单次读取缓冲

/*
 * 清空 I2S RX 环形缓冲，丢弃录音开始前的旧音频数据。
 * 按驱动内部 64 帧上限循环读取，直到缓冲为空。
 */
static void audio_drain_rx(void)
{
    while (es8311_i2s_read_mono(s_pcm, AUDIO_READ_FRAMES) > 0) {
        // 只丢弃，不保存
    }
}

/*
 * 轮询 I2S RX 并处理当前数据：
 *   录音中：把 PCM 追加写入 WAV 文件；
 *   未录音：直接丢弃，防止 RX DMA 环形缓冲满后停止。
 * 同时向 TX 补静音，维持 I2S 主时钟持续输出。
 * 返回 true 正常，false 表示录音写卡失败。
 */
static bool audio_poll(void)
{
    while (true) {
        uint32_t frames = es8311_i2s_read_mono(s_pcm, AUDIO_READ_FRAMES);

        if (frames == 0)
            break;

        if (s_recording) {
            if (wav_recorder_push(s_pcm, frames) != BK_OK)
                return false;
        }
    }

    // ES8311 作为 I2S slave 需要 BK7258 持续输出 BCLK/LRCK，TX 发静音维持时钟
    es8311_i2s_write_silence(AUDIO_TX_TOPUP);
    return true;
}

static void recording_start(void)// 开始录音：音频未就绪时尝试重新初始化 ES8311，然后创建 WAV文件
{
    bk_err_t ret;
    if (!s_audio_ready) {// 如果音频未就绪，尝试重新初始化 ES8311
        ret = es8311_init();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "es8311 init failed, ret=%d\r\n", ret);
            return;
        }
        s_audio_ready = true;
    }

    
    audio_drain_rx();// 丢掉按键前积压在 RX 里的旧数据，避免 WAV 开头带入录音前声音

    ret = wav_recorder_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "start recording failed\r\n");
        return;
    }

    s_recording = true;
    BK_LOGI(TAG, "start\r\n");
}

static void recording_stop(void)// 结束录音：回写 WAV 头并关闭文件，无论成功与否都打印 end 表示录音结束
{
    bk_err_t ret = wav_recorder_stop();

    s_recording = false;
    BK_LOGI(TAG, "end\r\n");
    if (ret != BK_OK)
        BK_LOGE(TAG, "save wav failed\r\n");
}

int main(void)
{
    bk_err_t ret;

    bk_init();
    BK_LOGI(TAG, "Voice_Recording1 start!\r\n");
    ret = key_scan_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "key init failed, ret=%d\r\n", ret);
        while (1)
            rtos_delay_milliseconds(1000);   // GPIO 异常时保持任务存活，避免反复重启
    }

    // 没插卡或卡未格式化时每 2s 重试，插卡后自动继续
    while (sd_mount() != 0) {
        BK_LOGW(TAG, "SD mount failed, check card/wiring, retry in 2s\r\n");
        rtos_delay_milliseconds(2000);       // 挂载重试间隔 2s
    }
    BK_LOGI(TAG, "SD card mounted at /sd0\r\n");

    BK_LOGI(TAG, "record path: %s/rec_xxxx.wav\r\n", WAV_RECORD_DIR);
    if (wav_recorder_prepare() != BK_OK)
        BK_LOGE(TAG, "record dir prepare failed!\r\n");

    ret = es8311_init();
    if (ret == BK_OK) {
        s_audio_ready = true;
        BK_LOGI(TAG, "ES8311 ready, press P17 to start/stop recording\r\n");
    } else {
        // 不返回 main；接好 ES8311 后按 P17 按键会重新初始化并开始录音
        BK_LOGE(TAG, "ES8311 init failed, ret=%d, press P17 to retry\r\n", ret);
    }

    while (1) {
        uint8_t events = key_scan();
        if (events & KEY_EVENT_P17) {
            if (s_recording)
                recording_stop();
            else
                recording_start();
        }

        if (s_audio_ready) {
            if (!audio_poll() && s_recording) {
                BK_LOGE(TAG, "wav write failed, stop recording\r\n");
                recording_stop();
            }
        }

        rtos_delay_milliseconds(5);   // 音频轮询周期 5ms
    }

    return 0;
}
