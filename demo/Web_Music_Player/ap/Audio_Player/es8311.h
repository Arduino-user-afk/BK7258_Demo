#ifndef __ES8311_H__
#define __ES8311_H__

#include <common/bk_include.h>
#include <stdint.h>
#include <stdbool.h>
#include <driver/i2c.h>
#include <driver/gpio.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ES8311 + NS4150B 语音播放输出模块（只使用 DAC 播放，不使用麦克风/ADC）。
 *
 * 硬件接线（BK7258 AP 侧）：
 *   I2C1: P42=SCL, P43=SDA（外部 4.7k 上拉到 3.3V 逻辑电源）
 *   I2S group0: P6=SCLK, P7=LRCK, P9=DIN（BK DOUT -> ES8311 DIN）
 *               P28=MCLK（当前默认由 BCLK*8 给 ES8311 提供内部时钟，P28 可接但未使用）
 *   P8=DOUT 为 ES8311 麦克风数据输出，本项目只播放不使用，无需连接
 *   其他: ES8311 VCC=3.3V/5V 按模块要求，NS4150B 5V，共地；NS4150B 输出接喇叭
 *
 * 采样规格：16bit、标准 I2S、左/右声道交错（16R16L 打包），
 * 采样率由 MP3 帧信息决定（常见 44100Hz / 48000Hz）。
 */

// AVRCP 绝对音量范围 0~127
#define ES8311_VOLUME_MAX   127

/*
 * ES8311 控制接口使用模拟 I2C（ID=2）映射到 P42/P43。
 * OLED 已占用硬件 I2C1（P0/P1），BK7258 的 I2C1 引脚组互斥，
 * 因此 ES8311 改用 GPIO 模拟 I2C，避免播放时把 OLED 总线切走。
 */
#define ES8311_I2C_ID               ((i2c_id_t)2)
#define ES8311_I2C_SCL_PIN          GPIO_42
#define ES8311_I2C_SDA_PIN          GPIO_43
#define ES8311_I2C_TIMEOUT_MS       100

/*
 * 初始化并打开 ES8311 DAC 播放输出。
 * sample_rate：MP3 帧的采样率 Hz，例如 44100/48000。
 * 返回 BK_OK 成功；失败时已回滚本次打开的资源并返回错误码。
 * 副作用：占用 P6/P7/P9/P28、I2C1 P42/P43；若之前已打开会先关闭旧 I2S。
 */
bk_err_t es8311_open(uint32_t sample_rate);

/*
 * 关闭 ES8311 播放输出并释放 I2S group0 TX 资源。
 * 副作用：停止 I2S TX；ES8311 寄存器配置和 I2C 保持就绪，下次 open 可快速重建。
 */
void es8311_close(void);

/*
 * 设置数字音量。
 * volume：0~127，0 静音，127 为原始 PCM 幅度。
 * 返回 BK_OK。
 */
bk_err_t es8311_set_volume(uint8_t volume);

/*
 * 写入解码后的 16bit PCM 并等待发送到 ES8311。
 * pcm：PCM 样本指针，16bit 有符号；frames：每声道采样帧数；
 * channels：声道数，1=单声道，2=立体声交错。
 * 返回实际写入的帧数；未打开时返回 0。
 * 副作用：TX 环形缓冲满时每次延时 1ms 等待 DMA 释放空间。
 */
int es8311_write_pcm(const int16_t *pcm, uint32_t frames, uint8_t channels);

/*
 * 等待 I2S TX 环形缓冲中的 PCM 播完，避免关闭时截断尾音。
 * 最多等待 300ms；未打开时直接返回。
 */
void es8311_drain(void);

#ifdef __cplusplus
}
#endif

#endif /* __ES8311_H__ */
