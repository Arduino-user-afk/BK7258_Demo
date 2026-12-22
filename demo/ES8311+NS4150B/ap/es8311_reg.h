#ifndef __ES8311_REG_H__
#define __ES8311_REG_H__

#include <common/bk_err.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ES8311 内部 ADC->DAC 寄存器回环（方式 2）接口。
 *
 * 数据流：
 *   MIC -> ES8311 PGA/ADC -> 芯片内部 ADC2DAC_SEL 路由 -> DAC -> NS4150B -> 喇叭
 * 音频不经过 BK7258 I2S TX/RX 转发，MCU 只负责通过 I2C 打开内部回环寄存器，
 * 同时让 BK7258 I2S 继续输出 BCLK/LRCK，给 ES8311 提供工作时钟。
 */

/*
 * 进入方式 2：置位 ES8311 寄存器 0x44 bit7（ADC2DAC_SEL），
 * 让 ADC 数据在芯片内部直接送入 DAC。
 * 返回 BK_OK 成功，其他值表示 I2C 读写失败。
 */
bk_err_t es8311_reg_mode2_enter(void);

/*
 * 方式 2 单次处理：不转发 PCM，只丢弃 I2S RX 数据并向 TX 写静音，
 * 以维持 BK7258 I2S group0 输出的 BCLK/LRCK 和 DMA 运行。
 * 建议在 main 循环中每 5ms 调用一次。
 */
void es8311_reg_mode2_process(void);

#ifdef __cplusplus
}
#endif

#endif /* __ES8311_REG_H__ */
