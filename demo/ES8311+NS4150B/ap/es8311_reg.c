/*
 * ES8311 + NS4150B 音频环回测试 —— 方式 2：ES8311 内部 ADC->DAC 回环
 *
 * 数据流：
 *   MIC -> ES8311 PGA/ADC -> 寄存器 0x44 bit7(ADC2DAC_SEL) 内部路由
 *       -> ES8311 DAC -> NS4150B -> 喇叭
 *
 * 与方式 1 的区别：
 *   - 方式 1 由 BK7258 读取 I2S RX 后再写 I2S TX，PCM 经过 MCU；
 *   - 方式 2 只在 ES8311 寄存器中打开内部 ADC->DAC，PCM 不经过 MCU 转发。
 *
 * 注意：ES8311 内部 ADC/DAC 仍需要 BCLK/LRCK 工作时钟，所以 BK7258 I2S
 * group0 仍然保持运行，只是 MCU 不把 RX 数据转发到 TX。
 */

#include "es8311_reg.h"
#include "es8311.h"

#include <components/log.h>

#define TAG "ES8311_REG"

/* ES8311 寄存器 0x44：bit7=ADC2DAC_SEL，置 1 表示 ADC 内部直通 DAC */
#define ES8311_REG_GPIO_LOOPBACK        0x44
#define ES8311_BIT_ADC2DAC_SEL          0x80
#define ES8311_REG14_MIC_GAIN           0x14
#define ES8311_REG32_DAC_VOLUME         0x32

/*
 * 进入方式 2：设置 ES8311 ADC2DAC_SEL 位，开启芯片内部 ADC->DAC 回环。
 * 返回 BK_OK 成功，其他值表示 I2C 读写失败。
 * 副作用：修改 ES8311 寄存器 0x44，后续 DAC 输出来自内部 ADC 而不是 I2S DIN。
 */
bk_err_t es8311_reg_mode2_enter(void)
{
    uint8_t val;
    bk_err_t ret;

    ret = es8311_read_reg(ES8311_REG_GPIO_LOOPBACK, &val);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "read reg 0x44 failed, ret=%d\n", ret);
        return ret;
    }

    val |= ES8311_BIT_ADC2DAC_SEL;
    ret = es8311_write_reg(ES8311_REG_GPIO_LOOPBACK, val);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "write reg 0x44=0x%02x failed, ret=%d\n", (unsigned int)val, ret);
        return ret;
    }

    /*
     * 方式 2 不经过 MCU，没有 AFC/AGC，芯片内部环路增益过高会直接啸叫，
     * 因此进入方式 2 时主动降低 PGA 和 DAC 数字音量；切回方式 1 时再恢复。
     */
    ret = es8311_write_reg(ES8311_REG14_MIC_GAIN,
                           (uint8_t)(0x10 | ES8311_MODE2_PGA_GAIN_SETTING));
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG32_DAC_VOLUME,
                               ES8311_MODE2_DAC_VOLUME_SETTING);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "mode2 set gain failed, ret=%d\n", ret);
        return ret;
    }

    BK_LOGI(TAG, "mode_2 active: internal ADC2DAC loopback, reg44=0x%02x\n",
            (unsigned int)val);
    return BK_OK;
}

/*
 * 方式 2 单次处理（非阻塞）：
 *   1. 读出并丢弃 I2S RX 数据，避免 RX DMA 长期被环形缓冲堵住；
 *   2. 向 I2S TX 写静音，维持 TX DMA 和 I2S 时钟运行。
 * 每 5ms 调用一次，写入 80 帧静音正好对应 16kHz 下 5ms 的数据量。
 */
void es8311_reg_mode2_process(void)
{
    es8311_i2s_discard_rx();
    es8311_i2s_write_silence(ES8311_SAMPLE_HZ / 200);   // 16000 / 200 = 80 帧 = 5ms
}
