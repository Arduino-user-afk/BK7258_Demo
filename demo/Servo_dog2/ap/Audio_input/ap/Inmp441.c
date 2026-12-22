/*
 * INMP441 I2S 数字麦克风采集模块（Online_ASR 可选麦克风）
 *
 *   group1 (P40/P41/P42)：INMP441 RX
 *     INMP441 SD -> P42(I2S2_DIN) -> I2S RX DMA 环形缓冲
 *        -> 取左声道 32bit 原始字 -> 右移得到 16bit 单声道 PCM
 *        -> ap_main.c 的 mic_read_chunk() 交给网络层上传
 *
 * 本模块只在 voice_control.h 中 VOICE_MIC_SELECT = 1 时启用；
 * 默认 VOICE_MIC_SELECT = 0 使用 ES8311，不会初始化 group1。
 *
 * 为什么用轮询而不是 DMA 回调：
 *   原 SDK 的 I2S 驱动大量接口通过全局 cfg_index 选择控制器，且 DMA 完成
 *   中断里也按该全局 index 查找 drv_info。两组 I2S 同时工作时，中断上下文
 *   无法可靠判断当前属于哪一组，因此这里不注册 DMA 完成回调，主循环通过
 *   ring buffer 的读写指针轮询搬运数据，并在每次驱动调用前用
 *   bk_i2s_select_group() 显式切换控制器。
 */

#include "Inmp441.h"

#include <string.h>
#include <common/bk_include.h>
#include <os/os.h>
#include <components/log.h>
#include <driver/i2s.h>
#include <driver/i2s_types.h>
#include <driver/audio_ring_buff.h>

#define TAG "INMP441"

#define RX_DMA_SIZE         4096   // RX DMA 环形缓冲 4096 字节，16kHz 下约 32ms
#define TX_DUMMY_SIZE       4096   // group1 伴生 TX 环形缓冲，持续输出静音以驱动主模式时钟
#define RX_FRAME_BYTES      8      // 32bit 立体声一帧：左声道 4 字节 + 右声道 4 字节

static RingBufferContext *s_rx_rb;   // group1 RX DMA 环形缓冲，由 I2S 驱动分配
static RingBufferContext *s_tx_rb;   // group1 伴生 TX 环形缓冲，只发静音，P43 不接线
static uint32_t s_rx_raw[INMP441_CHUNK_SAMPLES * 2];  // 一次读出的原始 32bit 立体声数据
                                                      // 每帧 2 个字，长度按最大 chunk 预留
static uint8_t s_use_left = INMP441_USE_LEFT;         // 当前选用的声道：1=左，0=右

bk_err_t inmp441_init(void)
{
    i2s_config_t cfg = DEFAULT_I2S_CONFIG();   // 先取 SDK 默认配置，再覆盖本工程需要的字段
    bk_err_t ret;                               // 保存每一步初始化调用的返回码

    // 初始化 I2S 公共驱动：打开 APLL/时钟/电源，只需在第一次使用 I2S 时调用
    ret = bk_i2s_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s driver init failed, ret=%d\n", ret);
        return ret;
    }

    // 所有驱动调用前显式选中 group1，避免和 group0 的配置/操作互相干扰；
    // SDK 的 cfg_index 是全局的，这里必须按当前操作的组切换
    bk_i2s_select_group(I2S_GPIO_GROUP_1);

    // 主模式：BK7258 输出 P40(SCK)/P41(WS)，接收 P42(SD)
    cfg.role = I2S_ROLE_MASTER;
    cfg.work_mode = I2S_WORK_MODE_I2S;              // 标准 I2S Philips 格式，适配 INMP441
    cfg.lrck_invert = I2S_LRCK_INVERT_DISABLE;      // 不反相 LRCK，左声道对应 WS 低电平
    cfg.sck_invert = I2S_SCK_INVERT_DISABLE;        // 不反相 SCK，INMP441 下降沿输出数据
    cfg.lsb_first_en = I2S_LSB_FIRST_DISABLE;       // 高位先发（MSB first）
    cfg.data_length = 32;                           // 每个声道 32bit slot，满足 INMP441 的 32bit 帧
    cfg.pcm_chl_num = 2;                            // 立体声帧，FIFO 中左右声道交替出现
    cfg.store_mode = I2S_LRCOM_STORE_LRLR;          // 每个 32bit FIFO 字是一个声道样本，按 L/R 交替
    cfg.samp_rate = INMP441_SAMPLE_RATE;            // 16kHz，必须与 group0/TX 输出采样率一致

    // GPIO_GROUP_1 固定映射：P40=CLK、P41=SYNC、P42=DIN、P43=DOUT
    // 初始化时会把 P40/P41 设为输出、P42 设为输入，并配置 P43 为空闲输出
    ret = bk_i2s_init(I2S_GPIO_GROUP_1, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s group1 init failed, ret=%d\n", ret);
        goto fail_driver;                           // i2s_init 失败：只需要关闭公共驱动
    }

    // 初始化 group1 的通道 1 RX 以及对应的 DMA 环形缓冲。
    // data_handle_cb 传 NULL：不注册 DMA 完成中断，主循环通过轮询 ring buffer 取数据
    ret = bk_i2s_chl_init(I2S_CHANNEL_1, I2S_TXRX_TYPE_RX, RX_DMA_SIZE, NULL, &s_rx_rb);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s rx channel init failed, ret=%d\n", ret);
        goto fail_i2s;                              // 通道初始化失败：需要撤销 group1 配置
    }

    // 同组再开一路 TX 通道持续发静音：部分主模式配置下只有 RX 通道时
    // 控制器不输出 SCK/WS，导致 INMP441 收不到时钟，RX FIFO 一直为空。
    // P43(DOUT) 不接任何器件，只用于让 group1 时钟持续运行。
    ret = bk_i2s_chl_init(I2S_CHANNEL_1, I2S_TXRX_TYPE_TX, TX_DUMMY_SIZE, NULL, &s_tx_rb);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s dummy tx channel init failed, ret=%d\n", ret);
        goto fail_i2s;                              // 伴生 TX 初始化失败：整体回滚
    }

    BK_LOGI(TAG, "init ok: group1 P40=SCK P41=WS P42=SD, %dHz, 32bit slot, left channel\n",
            INMP441_SAMPLE_HZ);
    return BK_OK;

fail_i2s:
    // 切回 group1 后撤销本组 I2S 的寄存器/时钟配置，避免留下半初始化状态
    bk_i2s_select_group(I2S_GPIO_GROUP_1);
    bk_i2s_deinit();
fail_driver:
    // 关闭公共 I2S 驱动（APLL/电源），完成失败回滚
    bk_i2s_driver_deinit();
    s_rx_rb = NULL;                                 // 清空本地缓冲指针，防止后续误用
    s_tx_rb = NULL;                                 // 伴生 TX 缓冲指针一并清空
    return ret;
}

bk_err_t inmp441_start(void)
{
    static uint32_t silence[INMP441_CHUNK_SAMPLES];  // 伴生 TX 发送的全 0 静音帧
    bk_err_t ret;                                   // 保存启动结果
    uint32_t written = 0;                           // 已预填的静音字节数

    if (!s_rx_rb || !s_tx_rb) {
        BK_LOGE(TAG, "rx/tx not initialized\n");
        return BK_FAIL;                             // 未初始化时禁止启动
    }

    // 启动前切回 group1，bk_i2s_start() 内部按当前 cfg index 操作
    bk_i2s_select_group(I2S_GPIO_GROUP_1);

    // 先往伴生 TX 环形缓冲填满静音，保证启动后 TX DMA 不会空转导致欠载
    while (written < TX_DUMMY_SIZE) {
        uint32_t w = ring_buffer_write(s_tx_rb, (uint8_t *)silence, sizeof(silence));

        if (w == 0)
            break;
        written += w;
    }

    // 同时启动 group1 TX/RX DMA 并使能 I2S 控制器，P40/P41 持续输出时钟
    ret = bk_i2s_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "start group1 i2s failed, ret=%d\n", ret);
        return ret;
    }

    BK_LOGI(TAG, "start ok: group1 RX + dummy TX, prefill=%u\n", (unsigned int)written);
    return BK_OK;
}

// 取绝对值并限制在 16bit 范围，用于自动选择有效声道
static uint16_t peak_abs(int16_t sample)
{
    return (sample < 0) ? (uint16_t)(-(int32_t)sample) : (uint16_t)sample;
}

int inmp441_read(int16_t *pcm, uint32_t timeout_ms)
{
    uint32_t fill;          // ring buffer 当前可读字节数
    uint32_t bytes;         // 本次准备读取的字节数（已按完整帧对齐）
    uint32_t got;           // ring_buffer_read() 实际读到的字节数
    uint32_t frames;        // 本次转换出的单声道样本数
    uint32_t i;             // 遍历原始帧的循环变量
    uint32_t waited = 0;    // 已经等待的毫秒数，用于超时判断
    uint32_t ch_word;       // 当前选用声道对应的 32bit 字下标：0=左，1=右
    uint16_t chunk_peak_l = 0;  // 本次读取到的左声道峰值
    uint16_t chunk_peak_r = 0;  // 本次读取到的右声道峰值

    if (!s_rx_rb || !pcm)
        return 0;                               // 参数无效或 RX 未初始化，直接返回 0

    fill = ring_buffer_get_fill_size(s_rx_rb);
    // DMA 持续写入 RX 环形缓冲，轮询等待直到有完整的一帧或超时
    while ((fill < RX_FRAME_BYTES) && (waited < timeout_ms)) {
        rtos_delay_milliseconds(1);              // 每次让出 1ms，避免空转占用 CPU
        waited++;
        fill = ring_buffer_get_fill_size(s_rx_rb);  // 重新查询 DMA 已写入的可读数据量
    }
    if (fill < RX_FRAME_BYTES)
        return 0;                               // 超时仍不足一帧，返回 0 由上层稍后重试

    // 只按完整立体声帧读取，避免奇数字导致后续 L/R 声道错位
    bytes = fill & ~(RX_FRAME_BYTES - 1U);
    // 限制单次读取不超过本地临时缓冲和单声道输出缓冲的最大容量
    if (bytes > INMP441_CHUNK_SAMPLES * RX_FRAME_BYTES)
        bytes = INMP441_CHUNK_SAMPLES * RX_FRAME_BYTES;
    if (bytes < RX_FRAME_BYTES)
        return 0;

    // 从 RX 环形缓冲读出 bytes 字节原始数据，并推进环形缓冲读指针
    got = ring_buffer_read(s_rx_rb, (uint8_t *)s_rx_raw, bytes);
    frames = got / RX_FRAME_BYTES;               // 实际读到的完整立体声帧数
    if (frames == 0)
        return 0;

    // 先分别统计左右声道的峰值，判断哪一路才是有麦克风数据的那一路：
    // 如果 I2S FIFO 的 L/R 起始相位和预期相反，选错声道会一直输出 0（无声）
    for (i = 0; i < frames; i++) {
        int16_t l = (int16_t)((int32_t)s_rx_raw[i * 2] >> INMP441_RAW_SHIFT);
        int16_t r = (int16_t)((int32_t)s_rx_raw[i * 2 + 1] >> INMP441_RAW_SHIFT);
        uint16_t pl = peak_abs(l);
        uint16_t pr = peak_abs(r);

        if (pl > chunk_peak_l)
            chunk_peak_l = pl;
        if (pr > chunk_peak_r)
            chunk_peak_r = pr;
    }

    // 自动声道选择：当前声道几乎为 0，而另一声道明显有信号时切换。
    // 正常 L/R 接 GND 时为左声道；仅当相位/声道接反时自动纠正。
    if (s_use_left) {
        if ((chunk_peak_l < 8) && (chunk_peak_r > 64)) {
            s_use_left = 0;
            BK_LOGI(TAG, "auto select right channel, L=%u R=%u\n", chunk_peak_l, chunk_peak_r);
        }
    } else {
        if ((chunk_peak_r < 8) && (chunk_peak_l > 64)) {
            s_use_left = 1;
            BK_LOGI(TAG, "auto select left channel, L=%u R=%u\n", chunk_peak_l, chunk_peak_r);
        }
    }

    // 左右声道在 32bit FIFO 字中交替排列：L 在偶数下标，R 在奇数下标
    ch_word = s_use_left ? 0U : 1U;
    for (i = 0; i < frames; i++) {
        // 取出当前帧有效声道的 32bit 原始字
        int32_t raw = (int32_t)s_rx_raw[i * 2 + ch_word];

        // INMP441 的 24bit 补码数据位于 32bit 字的高 24bit，
        // 算术右移 16bit 取最高 16bit，得到 16bit 有符号 PCM 样本
        pcm[i] = (int16_t)(raw >> INMP441_RAW_SHIFT);
    }

    return (int)frames;                           // 返回本次生成的单声道样本数
}

void inmp441_deinit(void)
{
    // 先停止本组 DMA/I2S；group0 由 max98357_deinit() 负责释放
    bk_i2s_select_group(I2S_GPIO_GROUP_1);        // 切换 cfg index，确保操作的是 group1
    bk_i2s_stop();                                // 停止 RX DMA，I2S 时钟随之停止
    bk_i2s_deinit();                              // 关闭 group1 I2S 配置并释放 DMA/ring buffer
    bk_i2s_driver_deinit();                       // 关闭公共驱动时钟/电源

    s_rx_rb = NULL;                               // 清空本地指针，标记 RX 不可再使用
    s_tx_rb = NULL;                               // 清空伴生 TX 指针
}
