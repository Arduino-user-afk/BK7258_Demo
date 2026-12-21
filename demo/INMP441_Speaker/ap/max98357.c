/*
 * MAX98357 I2S 功放输出模块
 *
 * 使用独立的 I2S group0（P6/P7/P9），与 INMP441 的 group1（P40/P41/P42）
 * 分开控制，两组采样率都设为 16kHz：
 *
 *   group0 TX (P6=BCLK, P7=LRC, P9=DIN) -> MAX98357
 *
 * group0 采用 16bit slot、16R16L 存储模式：
 *   TX DMA 每个 32bit FIFO 字打包一帧立体声数据 {R[31:16], L[15:0]}，
 *   本模块把 16bit 单声道复制到 L/R 后打包成 32bit 字写入 TX 环形缓冲。
 *
 * 与 Inmp441.c 一样不使用 DMA 完成回调，通过 ring buffer 指针轮询维护
 * 发送缓冲，避免两组 I2S 同时工作时中断上下文全局 cfg index 冲突。
 */

#include "max98357.h"

#include <string.h>
#include <common/bk_include.h>
#include <os/os.h>
#include <components/log.h>
#include <driver/i2s.h>
#include <driver/i2s_types.h>
#include <driver/audio_ring_buff.h>

#define TAG "MAX98357"

#define TX_DMA_SIZE         4096   // TX DMA 环形缓冲 4096 字节，16kHz/16bit 立体声约 64ms
#define TX_CHUNK_SAMPLES    64     // 每次转换 64 个单声道样本，降低单次打包临时缓冲大小
#define TX_FRAME_BYTES      4      // {16bit R, 16bit L} 打包在一个 32bit 字中，即 4 字节/帧

static RingBufferContext *s_tx_rb;   // group0 TX DMA 环形缓冲，由 I2S 驱动分配
static uint32_t s_tx_pack[TX_CHUNK_SAMPLES];  // 16R16L 打包缓冲：一个字对应一帧立体声

bk_err_t max98357_init(i2s_samp_rate_t samp_rate)
{
    i2s_config_t cfg = DEFAULT_I2S_CONFIG();   // 从 SDK 默认配置开始，再覆盖本工程字段
    bk_err_t ret;                               // 保存每一步初始化调用的返回码

    // 切换全局 cfg index 到 group0，后续驱动调用都作用于 P6/P7/P9
    bk_i2s_select_group(I2S_GPIO_GROUP_0);

    // 独立 TX 主模式：BK7258 输出 BCLK/LRC 给 MAX98357
    cfg.role = I2S_ROLE_MASTER;
    cfg.work_mode = I2S_WORK_MODE_I2S;              // 标准 I2S 格式，MAX98357 自动识别
    cfg.lrck_invert = I2S_LRCK_INVERT_DISABLE;      // 不反相 LRCK
    cfg.sck_invert = I2S_SCK_INVERT_DISABLE;        // 不反相 SCK
    cfg.lsb_first_en = I2S_LSB_FIRST_DISABLE;       // MSB first
    cfg.data_length = 16;                           // 16bit slot，与 INMP441 侧独立配置
    cfg.pcm_chl_num = 2;                            // 立体声帧
    cfg.store_mode = I2S_LRCOM_STORE_16R16L;        // 一个 32bit 字打包 {R[15:0], L[15:0]}
    cfg.samp_rate = samp_rate;                      // 必须与 INMP441 采样率一致，由调用者传入

    // GPIO_GROUP_0 固定映射：P6=CLK、P7=SYNC、P8=DIN、P9=DOUT，
    // 这里只使用 P6/P7 输出时钟和 P9 输出数据，P8 不接线
    ret = bk_i2s_init(I2S_GPIO_GROUP_0, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s group0 init failed, ret=%d\n", ret);
        return ret;
    }

    // 初始化 group0 的通道 1 TX 及 DMA 环形缓冲；
    // 不注册 DMA 完成回调，由 max98357_write() 轮询可用空间并写入
    ret = bk_i2s_chl_init(I2S_CHANNEL_1, I2S_TXRX_TYPE_TX, TX_DMA_SIZE, NULL, &s_tx_rb);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s tx channel init failed, ret=%d\n", ret);
        // 通道初始化失败：撤销 group0 配置，避免残留半初始化状态
        bk_i2s_select_group(I2S_GPIO_GROUP_0);
        bk_i2s_deinit();
        s_tx_rb = NULL;
        return ret;
    }

    BK_LOGI(TAG, "init ok: group0 P6=BCLK P7=LRC P9=DIN, 16bit slot\n");
    return BK_OK;
}

bk_err_t max98357_start(void)
{
    static uint32_t silence[TX_CHUNK_SAMPLES];      // 全 0 静音帧，存放于 BSS 不占 Flash
    bk_err_t ret;                                   // 保存启动结果
    uint32_t written = 0;                           // 已写入 TX 环形缓冲的静音字节数

    if (!s_tx_rb) {
        BK_LOGE(TAG, "tx not initialized\n");
        return BK_FAIL;                             // 未初始化 TX 时禁止启动
    }

    // 切回 group0，保证后续 bk_i2s_start() 操作的是功放所在的 I2S 控制器
    bk_i2s_select_group(I2S_GPIO_GROUP_0);

    // 启动前预填静音：TX DMA 一开始就会从环形缓冲取数，
    // 如果缓冲为空会暂停或让功放输出杂音，因此先填满静音
    while (written < TX_DMA_SIZE) {
        // 每次写入一小块静音，返回 0 表示环形缓冲已满
        uint32_t w = ring_buffer_write(s_tx_rb, (uint8_t *)silence, sizeof(silence));

        if (w == 0)
            break;                                  // 已填满或没有更多空间，结束预填
        written += w;                               // 累加已写入字节数
    }

    // 启动 group0 TX DMA 并使能 I2S 时钟输出；
    // INMP441 的 group1 RX 由 inmp441_start() 单独启动
    ret = bk_i2s_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "start group0 i2s failed, ret=%d\n", ret);
        return ret;
    }

    BK_LOGI(TAG, "start ok: group0 TX, prefill=%u bytes\n", (unsigned int)written);
    return BK_OK;
}

int max98357_write(const int16_t *pcm, uint32_t samples)
{
    uint32_t done = 0;                              // 已成功写入 TX 缓冲的样本数

    if (!s_tx_rb || !pcm)
        return 0;                                   // 参数无效或 TX 未初始化，直接返回

    while (done < samples) {
        uint32_t n = samples - done;                // 本轮剩余待转换样本数
        uint32_t bytes;                             // 本轮打包后的总字节数
        uint32_t i;                                 // 遍历本轮样本的循环变量

        if (n > TX_CHUNK_SAMPLES)
            n = TX_CHUNK_SAMPLES;                   // 单次转换不超过临时打包缓冲大小

        // 16R16L：低 16bit 左声道，高 16bit 右声道，单声道复制到左右两侧；
        // 每个 16bit 样本打包成一个 32bit 字，正好对应 I2S 的一帧立体声数据
        for (i = 0; i < n; i++) {
            uint16_t s = (uint16_t)pcm[done + i];
            s_tx_pack[i] = ((uint32_t)s << 16) | (uint32_t)s;
        }

        bytes = n * TX_FRAME_BYTES;                 // 每帧 4 字节（32bit 打包字）
        // 把本轮打包数据完整写入 TX 环形缓冲；返回 0 表示剩余空间不足
        while (ring_buffer_write(s_tx_rb, (uint8_t *)s_tx_pack, bytes) == 0) {
            // TX 缓冲满时等待 DMA 消费释放空间，每次让出 1ms 避免空转
            rtos_delay_milliseconds(1);
        }
        done += n;                                  // 累计已完成样本数
    }

    return (int)done;                               // 返回成功写入的样本数
}

uint32_t max98357_get_free_size(void)
{
    if (!s_tx_rb)
        return 0;

    return ring_buffer_get_free_size(s_tx_rb);
}

void max98357_deinit(void)
{
    if (!s_tx_rb)
        return;                                     // 未初始化时无需释放

    // 切换 cfg index 到 group0 后停止并释放 TX 通道及 group0 配置
    bk_i2s_select_group(I2S_GPIO_GROUP_0);
    bk_i2s_stop();                                  // 停止 TX DMA，停止功放时钟输出
    bk_i2s_deinit();                                // 关闭 group0 I2S 并释放 DMA/ring buffer
    s_tx_rb = NULL;                                 // 清空本地指针，标记 TX 不可再使用
}
