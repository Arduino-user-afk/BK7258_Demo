/*
 * MAX98357 I2S 功放输出模块
 *
 * 使用 I2S group0（P6=BCLK、P7=LRC、P9=DIN），采用 16bit slot、
 * 立体声 16R16L 存储模式：每个 32bit TX FIFO 字打包一帧左右声道，
 * 低 16bit 为左声道，高 16bit 为右声道。
 *
 * 不使用 DMA 完成回调，由 max98357_write_pcm() 轮询 TX 环形缓冲剩余空间，
 * 避免蓝牙任务上下文和 DMA 中断之间的并发问题。
 */

#include "max98357.h"

#include <string.h>
#include <os/os.h>
#include <components/log.h>
#include <driver/i2s.h>
#include <driver/i2s_types.h>
#include <driver/audio_ring_buff.h>

#define TAG "MAX98357"

// TX DMA 环形缓冲 16384 字节，44.1kHz 下约 93ms 余量，用于吸收蓝牙数据抖动
#define TX_DMA_SIZE         16384
// 每次打包 64 帧，限制单次临时缓冲和写环形缓冲的粒度
#define TX_CHUNK_FRAMES     64
// 一帧立体声打包成一个 32bit 字
#define TX_FRAME_BYTES      4

static RingBufferContext *s_tx_rb;
static uint32_t s_pack_buf[TX_CHUNK_FRAMES];
static uint8_t s_volume = MAX98357_VOLUME_MAX;   // 默认最大数字音量，可用 max98357_set_volume 调整
static uint8_t s_opened;
static uint8_t s_driver_ready;      // I2S 公共时钟/APLL/电源是否已初始化

/*
 * 将采样率 Hz 转换为 SDK I2S 枚举值。
 * rate：采样率，单位 Hz；返回值：对应的 i2s_samp_rate_t。
 * 不在支持列表时回退到 44100Hz 并打印警告。
 */
static i2s_samp_rate_t rate_to_enum(uint32_t rate)
{
    switch (rate) {
    case 8000:
        return I2S_SAMP_RATE_8000;
    case 11025:
        return I2S_SAMP_RATE_11025;
    case 12000:
        return I2S_SAMP_RATE_12000;
    case 16000:
        return I2S_SAMP_RATE_16000;
    case 22050:
        return I2S_SAMP_RATE_22050;
    case 24000:
        return I2S_SAMP_RATE_24000;
    case 32000:
        return I2S_SAMP_RATE_32000;
    case 44100:
        return I2S_SAMP_RATE_44100;
    case 48000:
        return I2S_SAMP_RATE_48000;
    case 88200:
        return I2S_SAMP_RATE_88200;
    case 96000:
        return I2S_SAMP_RATE_96000;
    default:
        BK_LOGW(TAG, "unsupported rate %u, fallback 44100Hz\n", (unsigned int)rate);
        return I2S_SAMP_RATE_44100;
    }
}

/*
 * 有符号 16bit 饱和截断，防止软件音量缩放后溢出回绕。
 * v：32bit 中间样本值；返回值：限制到 [-32768, 32767] 的 16bit 值。
 */
static int16_t clamp16(int32_t v)
{
    if (v > 32767)
        return 32767;
    if (v < -32768)
        return -32768;
    return (int16_t)v;
}

bk_err_t max98357_open(uint32_t sample_rate)
{
    static uint32_t silence[TX_CHUNK_FRAMES];   // 全 0 静音帧，放在 BSS 节省 Flash
    i2s_config_t cfg = DEFAULT_I2S_CONFIG();
    bk_err_t ret;
    uint32_t written = 0;

    // 采样率切换时先关闭旧 I2S，避免残留配置和 DMA 数据
    max98357_close();

    // 必须先初始化 I2S 公共驱动：打开 AUDP_I2S 电源、选择并启动 APLL、
    // 打开 I2S 模块时钟。缺少这一步时寄存器配置看似成功，但 TX 没有时钟，
    // DMA 不会消费数据，最终 SBC 缓存被写满。
    if (!s_driver_ready) {
        ret = bk_i2s_driver_init();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "i2s driver init failed, ret=%d\n", ret);
            return ret;
        }
        s_driver_ready = 1;
    }

    bk_i2s_select_group(I2S_GPIO_GROUP_0);

    cfg.role = I2S_ROLE_MASTER;                 // BK7258 输出 BCLK/LRC
    cfg.work_mode = I2S_WORK_MODE_I2S;          // MAX98357 为 I2S 格式
    cfg.lrck_invert = I2S_LRCK_INVERT_DISABLE;
    cfg.sck_invert = I2S_SCK_INVERT_DISABLE;
    cfg.lsb_first_en = I2S_LSB_FIRST_DISABLE;
    cfg.data_length = 16;                       // 16bit slot
    cfg.pcm_chl_num = 2;                        // 左右双声道
    cfg.store_mode = I2S_LRCOM_STORE_16R16L;    // 32bit 字 = {R[15:0], L[15:0]}
    cfg.samp_rate = rate_to_enum(sample_rate);

    ret = bk_i2s_init(I2S_GPIO_GROUP_0, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s group0 init failed, ret=%d\n", ret);
        return ret;
    }

    ret = bk_i2s_chl_init(I2S_CHANNEL_1, I2S_TXRX_TYPE_TX, TX_DMA_SIZE, NULL, &s_tx_rb);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s tx channel init failed, ret=%d\n", ret);
        // 初始化失败回滚：撤销 group0 已写入的配置
        bk_i2s_select_group(I2S_GPIO_GROUP_0);
        bk_i2s_deinit();
        s_tx_rb = NULL;
        return ret;
    }

    // 启动前预填静音，避免 DMA 一开始取到未初始化内存产生爆音
    while (written < TX_DMA_SIZE) {
        uint32_t w = ring_buffer_write(s_tx_rb, (uint8_t *)silence, sizeof(silence));

        if (w == 0)
            break;
        written += w;
    }

    ret = bk_i2s_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s start failed, ret=%d\n", ret);
        bk_i2s_select_group(I2S_GPIO_GROUP_0);
        bk_i2s_deinit();
        s_tx_rb = NULL;
        return ret;
    }

    s_opened = 1;
    BK_LOGI(TAG, "open ok: %uHz stereo 16bit, prefill=%u bytes\n",
            (unsigned int)sample_rate, (unsigned int)written);
    return BK_OK;
}

void max98357_close(void)
{
    if (!s_opened)
        return;

    bk_i2s_select_group(I2S_GPIO_GROUP_0);
    bk_i2s_stop();
    bk_i2s_deinit();
    s_tx_rb = NULL;
    s_opened = 0;
}

bk_err_t max98357_set_volume(uint8_t volume)
{
    if (volume > MAX98357_VOLUME_MAX)
        volume = MAX98357_VOLUME_MAX;
    s_volume = volume;
    return BK_OK;
}

/*
 * 写入 PCM 到 MAX98357。
 * pcm：16bit 有符号样本；frames：每声道帧数；channels：1=单声道，2=立体声交错。
 * 返回值：实际写入的帧数；未打开或参数非法返回 0。
 * 副作用：TX 环形缓冲满时轮询等待 DMA 消费，每 1ms 让出一次 CPU。
 */
int max98357_write_pcm(const int16_t *pcm, uint32_t frames, uint8_t channels)
{
    uint32_t done = 0;      // 已写入的帧数

    if (!s_opened || !s_tx_rb || !pcm || channels < 1 || channels > 2)
        return 0;

    while (done < frames) {
        uint32_t n = frames - done;     // 剩余帧数
        uint32_t bytes;                 // 本次打包后的字节数
        uint32_t i;                     // 本次块内帧索引

        if (n > TX_CHUNK_FRAMES)
            n = TX_CHUNK_FRAMES;

        for (i = 0; i < n; i++) {
            int32_t mono;       // 混成单声道后的样本
            int32_t scaled;     // 应用数字音量后的样本
            uint16_t s;         // 最终 16bit 输出样本

            if (channels == 2) {
                // 立体声交错排列：pcm[2*i]=左声道，pcm[2*i+1]=右声道
                int32_t l = pcm[(done + i) * 2];
                int32_t r = pcm[(done + i) * 2 + 1];

                mono = (l + r) >> 1;            // 混成单声道，适配单声道功放
            } else {
                mono = pcm[done + i];
            }

            // 0~127 线性数字音量，127 为原始幅度
            scaled = (mono * (int32_t)s_volume) / MAX98357_VOLUME_MAX;
            s = (uint16_t)clamp16(scaled);
            // 16R16L：低 16bit 左声道，高 16bit 右声道，复制同一单声道样本
            s_pack_buf[i] = ((uint32_t)s << 16) | (uint32_t)s;
        }

        bytes = n * TX_FRAME_BYTES;

        // 环形缓冲满时等待 DMA 消费；每次让出 1ms，避免阻塞调度器
        while (ring_buffer_write(s_tx_rb, (uint8_t *)s_pack_buf, bytes) == 0)
            rtos_delay_milliseconds(1);

        done += n;
    }

    return (int)done;
}

/*
 * 等待 I2S TX 环形缓冲中的 PCM 播放完。
 * 返回时环形缓冲已空，并额外等待 20ms 让 DMA 把最后一段送完。
 * 用于一段语音合成结束后，避免立刻关闭/重开输出时截断尾音。
 */
void max98357_drain(void)
{
    uint32_t t0;

    if (!s_opened || !s_tx_rb)
        return;

    t0 = rtos_get_time();
    while (ring_buffer_get_free_size(s_tx_rb) < TX_DMA_SIZE) {
        if ((uint32_t)(rtos_get_time() - t0) >= 2000)   // 最长等待 2s
            break;
        rtos_delay_milliseconds(1);
    }
    rtos_delay_milliseconds(20);                        // 等 DMA 送完最后一个 32bit 帧
}
