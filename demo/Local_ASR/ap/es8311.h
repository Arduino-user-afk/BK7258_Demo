#ifndef __ES8311_H__
#define __ES8311_H__

#include <stdint.h>
#include <stdbool.h>
#include <driver/i2c.h>
#include <driver/gpio.h>
#include <driver/i2s.h>
#include <driver/i2s_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ES8311 + NS4150B 音频测试公共接口。
 *
 * 硬件接线（BK7258 AP 侧）：
 *   I2C1: P42=SCL, P43=SDA，外部 4.7k 上拉到 3.3V/1.8V 逻辑电源
 *   I2S0: P6=SCLK, P7=LRCK, P8=DOUT(接 ES8311 DOUT), P9=DIN(接 ES8311 DIN), P28=MCLK
 *   其他: VCC=5V, GND 共地；NS4150B 输出接喇叭
 *
 * 采样规格：16kHz、16bit、I2S 标准格式、立体声 slot（ES8311 为单声道 codec）。
 */

#define ES8311_SAMPLE_HZ            16000
#define ES8311_SAMPLE_RATE          I2S_SAMP_RATE_16000
/* 硬件 I2C 控制器 1；BK7258 共 2 个硬件 I2C，这里直接转成 i2c_id_t 避免枚举可见性问题 */
#define ES8311_I2C_ID               ((i2c_id_t)1)
#define ES8311_I2C_SCL_PIN          GPIO_42
#define ES8311_I2C_SDA_PIN          GPIO_43
#define ES8311_I2C_TIMEOUT_MS       100

/*
 * 声学回环增益配置（防止麦克风-喇叭近距离正反馈啸叫）：
 *   0x14[3:0]：模拟 PGA 增益，0~10 对应 0~30dB，每档 3dB。
 *              0x06=18dB（默认，比最大值 30dB 降 12dB），声音太小可调到 0x08(24dB)。
 *   0x32：DAC 数字音量，0xBF=0dB，数值每减 1 约 -0.5dB。
 *              0xB7 约 -4dB；仍啸叫可继续降到 0xA7(-12dB) 或 0x9F(-16dB)。
 */
#define ES8311_PGA_GAIN_SETTING     0x06
#define ES8311_DAC_VOLUME_SETTING   0xB7

/*
 * 方式 2（ES8311 内部 ADC->DAC）不经过 MCU，无法做自适应陷波/AGC，
 * 默认额外压低 PGA 和 DAC 增益来减小声学环路增益、减轻啸叫。
 * 如果觉得方式 2 声音太小，可把这两个值调高。
 */
#define ES8311_MODE2_PGA_GAIN_SETTING   0x02    // 方式 2 PGA 增益 6dB
#define ES8311_MODE2_DAC_VOLUME_SETTING 0x9F    // 方式 2 DAC 数字音量约 -16dB

#define ES8311_I2S_GROUP            I2S_GPIO_GROUP_0
/* 推理期间可能无法及时读写 I2S，加大缓冲避免 RX 丢音频和 TX 欠载 */
#define ES8311_TX_DMA_SIZE          16384   // TX 环形缓冲 16384 字节，16kHz/16bit 立体声约 256ms
#define ES8311_RX_DMA_SIZE          24576   // RX 环形缓冲 24576 字节，16kHz/16bit 立体声约 384ms
#define ES8311_TX_PREFILL_BYTES     2048    // 启动前预填 2048 字节静音（约 32ms），避免开头杂音

/*
 * 是否使用 P28 输出的外部 MCLK 给 ES8311。
 * 0：ES8311 内部时钟由输入 BCLK 倍频得到（BCLK*8 = 4.096MHz），不依赖 P28 频率；
 * 1：ES8311 使用 MCLK 引脚（P28），要求 BK7258 在 P28 上输出 4.096MHz。
 * 默认使用方式 0，硬件上 P28 仍然接着，便于后续实测验证。
 */
#define ES8311_CLK_FROM_MCLK_PIN    0

/*
 * 初始化 ES8311：配置 I2C1（P42/P43）、初始化 ES8311 寄存器、
 * 初始化并启动 BK7258 group0 全双工 I2S。
 * 返回 BK_OK 成功，其他值失败。
 * 副作用：占用 I2C1、GPIO42/43、I2S group0 P6/P7/P8/P9/P28。
 */
bk_err_t es8311_init(void);

/*
 * 查询 ES8311 + I2S 是否已经初始化完成，CLI 命令可据此决定是否需要重新初始化。
 * 返回 true 表示已就绪，false 表示尚未就绪或初始化失败。
 */
bool es8311_is_ready(void);

/*
 * 反初始化 ES8311 测试所用 I2S 和 I2C 资源。
 * 调用前应确保已停止主循环中的模式处理。
 */
void es8311_deinit(void);

/*
 * 写 ES8311 单个寄存器。
 * reg：8bit 寄存器地址；val：写入值。
 * 返回 BK_OK 成功，其他值表示 I2C 通信失败。
 */
bk_err_t es8311_write_reg(uint8_t reg, uint8_t val);

/*
 * 读 ES8311 单个寄存器。
 * reg：8bit 寄存器地址；val：输出读取值，调用者保证非空。
 * 返回 BK_OK 成功，其他值表示 I2C 通信失败。
 */
bk_err_t es8311_read_reg(uint8_t reg, uint8_t *val);

/*
 * 读-改-写 ES8311 寄存器。
 * reg：寄存器地址；mask：要修改的位掩码；val：写入掩码内的新值。
 * 返回 BK_OK 成功，其他值表示 I2C 通信失败。
 */
bk_err_t es8311_update_reg(uint8_t reg, uint8_t mask, uint8_t val);

/*
 * 方式 1 进入函数：关闭 ES8311 内部 ADC→DAC 直通，恢复 I2S 数据通路。
 * 返回 BK_OK 成功。
 */
bk_err_t es8311_mode1_enter(void);

/*
 * 方式 1 单次处理函数：从 I2S RX 读取 PCM，经 MCU 缓冲后写回 I2S TX。
 * 非阻塞，建议在 main 循环中每 5ms 调用一次。
 */
void es8311_mode1_process(void);

/*
 * 从 I2S RX 环形缓冲读取立体声帧并拆成单声道 PCM。
 * pcm：输出 16bit 单声道样本；max_frames：最多读取帧数。
 * 返回实际读取的帧数，0 表示当前暂无数据。
 */
uint32_t es8311_i2s_read_mono(int16_t *pcm, uint32_t max_frames);

/*
 * 将单声道 PCM 复制到左右声道写入 I2S TX 环形缓冲。
 * pcm：16bit 单声道样本；frames：样本数。
 * 返回实际写入的帧数，缓冲满时可能小于 frames。
 */
uint32_t es8311_i2s_write_mono(const int16_t *pcm, uint32_t frames);

/*
 * 向 I2S TX 环形缓冲写入静音帧。
 * frames：静音帧数；缓冲满时提前返回。
 */
void es8311_i2s_write_silence(uint32_t frames);

/*
 * 丢弃 I2S RX 环形缓冲中的已有数据，防止 RX DMA 因缓冲满而停住。
 */
void es8311_i2s_discard_rx(void);

#ifdef __cplusplus
}
#endif

#endif /* __ES8311_H__ */
