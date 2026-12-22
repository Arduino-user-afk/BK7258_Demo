/*
 * INMP441 I2S 数字麦克风采集模块（BK7258 I2S group1 RX 侧）
 *
 * 本工程使用两组独立 I2S，引脚沿用各自原来的连接，不共用时钟：
 *   INMP441（I2S GPIO_GROUP_1）：
 *     P40/GPIO40 -> I2S2_CLK  -> INMP441 SCK
 *     P41/GPIO41 -> I2S2_SYNC -> INMP441 WS
 *     P42/GPIO42 -> I2S2_DIN  <- INMP441 SD
 *     INMP441 VDD -> 3V3，GND -> GND，L/R -> GND（左声道输出）
 *
 *   MAX98357（I2S GPIO_GROUP_0，见 max98357.h）：
 *     P6 -> BCLK，P7 -> LRC，P9 -> DIN
 *
 * 数据格式：
 *   INMP441 输出 24bit 补码数据，放在 32bit I2S slot 中，左声道有效；
 *   BK7258 group1 配置为 32bit slot、LRLR 交替存储，
 *   RX DMA 每帧收到 [左声道 32bit][右声道 32bit]，
 *   本模块取左声道，算术右移 16bit 得到 16bit 单声道 PCM。
 */

#ifndef __INMP441_H__
#define __INMP441_H__

#include <common/bk_include.h>
#include <driver/i2s_types.h>
// 两组 I2S 采样率必须一致，均为 16kHz；AX 输出侧也使用同一采样率
#define INMP441_SAMPLE_RATE     I2S_SAMP_RATE_16000
#define INMP441_SAMPLE_HZ       16000

// 每次 inmp441_read() 最多返回的 16bit 单声道样本数
#define INMP441_CHUNK_SAMPLES   128

// 起始声道：1=左声道（L/R 接 GND），0=右声道；
// 若运行中发现另一声道有明显信号，会自动切换到信号更强的声道并打印日志
#define INMP441_USE_LEFT        1

// 32bit 原始字中 24bit 数据的对齐位置：默认高 24bit，取高 16bit 右移 16 位
// 若实测数据右对齐，可改为 8
#define INMP441_RAW_SHIFT       16

/*
 * 初始化 I2S 驱动、group1 主控（P40/P41/P42）和 RX DMA 通道。
 * 返回 BK_OK 成功；失败时已回滚本次申请的资源。
 * 成功后需继续调用 max98357_init()/inmp441_start()/max98357_start()。
 */
bk_err_t inmp441_init(void);

/*
 * 启动 group1 I2S 接收（内部切换到 group1 后调用 bk_i2s_start()）。
 */
bk_err_t inmp441_start(void);

/*
 * 从 RX 环形缓冲读取并转换成 16bit 单声道 PCM。
 * pcm：输出缓冲区，至少能放 INMP441_CHUNK_SAMPLES 个 int16_t；
 * timeout_ms：环形缓冲数据不足时轮询等待的最长时间，单位 ms，0 表示不等待。
 * 返回本次转换得到的单声道样本数，0 表示当前没有足够数据。
 */
int inmp441_read(int16_t *pcm, uint32_t timeout_ms);

/*
 * 停止并释放 group1 I2S、RX 通道及驱动资源。
 * 仅供初始化失败回滚或测试结束时调用。
 */
void inmp441_deinit(void);

#endif
