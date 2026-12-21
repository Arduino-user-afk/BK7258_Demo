#ifndef __MAX98357_H__
#define __MAX98357_H__

#include <common/bk_include.h>
#include <driver/i2s_types.h>

/*
 * MAX98357 I2S 音频输出模块（BK7258 I2S group0 TX 侧）
 *
 * 接线保持原来的引脚（I2S GPIO_GROUP_0）：
 *   MAX98357 BCLK -> P6/GPIO6（I2S1_CLK）
 *   MAX98357 LRC  -> P7/GPIO7（I2S1_SYNC）
 *   MAX98357 DIN  -> P9/GPIO9（I2S1_DOUT）
 *   MAX98357 VIN  -> 3V3，GND -> GND
 *   MAX98357 SPK+/SPK- -> 扬声器
 *   MAX98357 GAIN/SD 悬空（默认增益、默认使能）
 *
 * 说明：
 *   - 本工程 RX（INMP441）用 group1，TX（MAX98357）用 group0，两组独立、
 *     不共用引脚和时钟；两组采样率必须设置为同一个值（16kHz）；
 *   - group0 配置为 16bit slot、立体声 16R16L 存储，
 *     TX DMA 每个 32bit 字打包一帧 {右声道[31:16], 左声道[15:0]}；
 *   - 输入为 16bit 单声道 PCM，本模块复制到左右声道后实时写入 TX 环形缓冲。
 */

/*
 * 初始化 group0 I2S 主控（P6/P7/P9）和 TX DMA 通道。
 * samp_rate：采样率，必须与 INMP441 侧保持一致（INMP441_SAMPLE_RATE）。
 * 返回 BK_OK 成功；失败时返回错误码。
 */
bk_err_t max98357_init(i2s_samp_rate_t samp_rate);

/*
 * 预填充静音数据并启动 group0 I2S 发送。
 * 调用前需先调用 max98357_init()。
 */
bk_err_t max98357_start(void);

/*
 * 写入单声道 16bit PCM 并实时输出到 MAX98357。
 * pcm：输入 PCM 数据；samples：样本数。
 * 返回实际写入的样本数。
 * 副作用：TX 环形缓冲满时轮询等待 DMA 释放空间，期间每次延时 1ms。
 */
int max98357_write(const int16_t *pcm, uint32_t samples);

/*
 * 查询 TX 环形缓冲剩余空闲字节数，用于运行日志判断 DMA 是否在搬运数据。
 * 如果空闲字节数一直为 0 或长期不变，说明 TX 缓冲没有继续被 DMA 消费。
 */
uint32_t max98357_get_free_size(void);

/*
 * 停止并释放 group0 I2S、TX 通道资源（仅用于初始化失败回滚或测试结束）。
 */
void max98357_deinit(void);

#endif
