#ifndef __MAX98357_H__
#define __MAX98357_H__

#ifdef __cplusplus
extern "C" {
#endif
#include <common/bk_include.h>
#include <stdint.h>

/*
 * MAX98357 I2S 功放输出模块（BK7258 I2S group0 TX）
 *
 * 接线保持原引脚：
 *   MAX98357 BCLK -> P6/GPIO6（I2S1_CLK）
 *   MAX98357 LRC  -> P7/GPIO7（I2S1_SYNC）
 *   MAX98357 DIN  -> P9/GPIO9（I2S1_DOUT）
 *   MAX98357 VIN  -> 3V3，GND -> GND
 *   MAX98357 SPK+ / SPK- -> 扬声器
 *
 * 设计说明：
 *   - BK7258 作为 I2S 主机输出 16bit、左右声道交错（16R16L）数据；
 *   - 支持 16kHz/44.1kHz/48kHz 等 SBC 常见采样率，打开时按蓝牙协商
 *     结果重新配置 I2S，采样率变化时先关闭再重建；
 *   - 输入支持单声道或立体声 16bit PCM，立体声会按 (L+R)/2 混成单声道后
 *     复制到左右声道，兼容 MAX98357 各种 SD_MODE 默认声道选择；
 *   - 数字音量 0~127 由 AVRCP 绝对音量控制，MCU 内做线性缩放。
 */

// AVRCP 绝对音量范围 0~127
#define MAX98357_VOLUME_MAX   6

/*
 * 打开 MAX98357 输出，按 sample_rate 重建 I2S group0 TX 并启动发送。
 * sample_rate：采样率，单位 Hz，常用 44100/48000。
 * 返回 BK_OK 成功；失败时已回滚释放资源并返回错误码。
 * 副作用：若之前已打开，会先关闭旧配置。
 */
bk_err_t max98357_open(uint32_t sample_rate);

/*
 * 关闭 MAX98357 输出并释放 I2S group0 TX 资源。
 */
void max98357_close(void);

/*
 * 设置数字音量。
 * volume：0~127，0 静音，127 为原始幅度。
 * 返回 BK_OK。
 */
bk_err_t max98357_set_volume(uint8_t volume);

/*
 * 写入解码后的 16bit PCM 并等待发送到 MAX98357。
 * pcm：PCM 样本指针，16bit 有符号；frames：每声道采样帧数；
 * channels：声道数，1=单声道，2=立体声交错。
 * 返回实际写入的帧数；未打开时返回 0。
 * 副作用：TX 环形缓冲满时每次延时 1ms 等待 DMA 释放空间。
 */
int max98357_write_pcm(const int16_t *pcm, uint32_t frames, uint8_t channels);

/*
 * 等待已写入 I2S 环形缓冲的 PCM 全部播放完成（带 2s 超时）。
 */
void max98357_drain(void);

#endif /* __MAX98357_H__ */

#ifdef __cplusplus
}
#endif
