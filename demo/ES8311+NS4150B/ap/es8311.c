/*
 * ES8311 + NS4150B 音频环回测试 —— 方式 1：MCU 软件中转回环
 *
 * 数据流：
 *   MIC -> ES8311 PGA/ADC -> DOUT(P8) -> BK7258 I2S RX -> MCU 软件缓冲
 *       -> BK7258 I2S TX -> DIN(P9) -> ES8311 DAC -> NS4150B -> 喇叭
 *
 * 本文件同时提供两种方式共用的底层能力：
 *   1. I2C1 读写 ES8311 寄存器（P42=SCL、P43=SDA）
 *   2. ES8311 基础工作参数初始化（16kHz/16bit/I2S/ADC+DAC 使能）
 *   3. BK7258 I2S group0 全双工收发（P6/P7/P8/P9/P28）
 *   4. 方式 1 的 MCU 转发处理函数 es8311_mode1_process()
 *
 * 方式 2（ES8311 内部 ADC->DAC 寄存器回环）放在 es8311_reg.c 中。
 */

#include "es8311.h"
#include "dsp.h"

#include <stddef.h>
#include <string.h>
#include <common/bk_include.h>
#include <os/os.h>
#include <components/log.h>
#include <driver/i2c.h>
#include <driver/gpio.h>
#include "gpio_driver.h"
#include <driver/i2s.h>
#include <driver/i2s_types.h>
#include <driver/audio_ring_buff.h>

#define TAG "ES8311"

/* ES8311 7bit I2C 地址：CE 接低为 0x18，CE 接高为 0x19 */
#define ES8311_I2C_ADDR_LOW             0x18
#define ES8311_I2C_ADDR_HIGH            0x19

/* ES8311 常用寄存器地址，数值来自数据手册/ESP-ADF 参考驱动 */
#define ES8311_REG00_RESET              0x00
#define ES8311_REG01_CLK_MANAGER        0x01
#define ES8311_REG02_CLK_DIV            0x02
#define ES8311_REG03_ADC_OSR            0x03
#define ES8311_REG04_DAC_OSR            0x04
#define ES8311_REG05_CLK_DIV            0x05
#define ES8311_REG06_BCLK_DIV           0x06
#define ES8311_REG07_LRCK_H             0x07
#define ES8311_REG08_LRCK_L             0x08
#define ES8311_REG09_SDP_IN             0x09    // DAC I2S 输入格式
#define ES8311_REG0A_SDP_OUT            0x0A    // ADC I2S 输出格式
#define ES8311_REG0D_SYS_POWER          0x0D
#define ES8311_REG0E_SYS_POWER          0x0E
#define ES8311_REG12_DAC_ENABLE         0x12
#define ES8311_REG14_MIC_GAIN           0x14
#define ES8311_REG15_ADC_RAMP           0x15
#define ES8311_REG16_ADC_SCALE          0x16
#define ES8311_REG17_ADC_VOLUME         0x17
#define ES8311_REG1B_ADC_HPF_S1         0x1B
#define ES8311_REG1C_ADC_EQ_HPF         0x1C
#define ES8311_REG31_DAC_MUTE           0x31
#define ES8311_REG32_DAC_VOLUME         0x32
#define ES8311_REG37_DAC_RAMP           0x37
#define ES8311_REG44_GPIO_LOOPBACK      0x44    // bit7=ADC2DAC_SEL，bit6:4=ADCDAT_SEL
#define ES8311_REG45_GP_CTRL            0x45
#define ES8311_REG_BIT_ADC2DAC          0x80    // 0x44 bit7：ADC 内部直通 DAC
#define ES8311_REG_FD_CHIP_ID1          0xFD    // 读回应为 0x83
#define ES8311_REG_FE_CHIP_ID2          0xFE    // 读回应为 0x11

typedef struct {
    uint8_t reg;
    uint8_t val;
} es8311_reg_pair_t;

static uint8_t s_i2c_addr = ES8311_I2C_ADDR_LOW;  // 探测成功后实际使用的 7bit 地址
static bool s_i2c_ready;                        // I2C1 与 P42/P43 是否已初始化
static bool s_codec_ready;                      // ES8311 基础寄存器是否已配置
static RingBufferContext *s_tx_rb;              // group0 TX 环形缓冲
static RingBufferContext *s_rx_rb;              // group0 RX 环形缓冲
static bool s_i2s_ready;                        // group0 I2S 是否已初始化并启动
static int16_t s_mode1_pcm[64];                 // 方式 1 单次中转的 PCM 缓冲

/* BK I2S 16R16L 模式的一个 32bit 字里包含左右两个 16bit 槽，这里用于临时打包/解包 */
static uint32_t s_i2s_words[64];

/* 16bit I2S 写缓冲：每个 32bit 字打包 {R[15:0], L[15:0]} */
static uint32_t s_tx_pack[64];

/* ---------------- I2C 与 ES8311 寄存器访问 ---------------- */

/*
 * 初始化 I2C1 并把它的 SCL/SDA 映射到 P42/P43。
 * 返回 BK_OK 成功，其他值失败。
 * 副作用：占用 P42/P43 并打开 I2C1 外设。
 */
static bk_err_t es8311_i2c_init(void)
{
    const i2c_config_t cfg = {
        .baud_rate = I2C_BAUD_RATE_100KHZ,
        .addr_mode = I2C_ADDR_MODE_7BIT,
        .slave_addr = 0,
    };
    bk_err_t ret;

    if (s_i2c_ready)
        return BK_OK;

    ret = bk_i2c_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2c driver init failed, ret=%d\n", ret);
        return ret;
    }

    /*
     * P42/P43 默认被 GPIO 默认配置占为 LCD_G2/LCD_B7，gpio_dev_map 在引脚
     * 已占用时会直接返回 BK_ERR_GPIO_INTERNAL_USED，必须先 unmap 再 map。
     * unmap 时 SDK 会打印一次 "gpio is used" 警告，这是预期行为。
     */
    gpio_dev_unmap(ES8311_I2C_SCL_PIN);
    gpio_dev_unmap(ES8311_I2C_SDA_PIN);
    ret = gpio_dev_map(ES8311_I2C_SCL_PIN, GPIO_DEV_I2C1_SCL);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "map P42 to I2C1_SCL failed, ret=%d\n", ret);
        return ret;
    }
    ret = gpio_dev_map(ES8311_I2C_SDA_PIN, GPIO_DEV_I2C1_SDA);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "map P43 to I2C1_SDA failed, ret=%d\n", ret);
        return ret;
    }
    bk_gpio_pull_up(ES8311_I2C_SCL_PIN);
    bk_gpio_pull_up(ES8311_I2C_SDA_PIN);

    ret = bk_i2c_init(ES8311_I2C_ID, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2c1 init failed, ret=%d\n", ret);
        return ret;
    }

    s_i2c_ready = true;
    rtos_delay_milliseconds(10);   // 等 I2C 总线和 ES8311 上电稳定 10ms
    return BK_OK;
}

/*
 * 写 ES8311 寄存器。
 * reg：寄存器地址；val：写入值。
 * 返回 BK_OK 成功，其他值表示 I2C 无应答或总线错误。
 */
bk_err_t es8311_write_reg(uint8_t reg, uint8_t val)
{
    i2c_mem_param_t param = {
        .dev_addr = s_i2c_addr,
        .mem_addr = reg,
        .mem_addr_size = I2C_MEM_ADDR_SIZE_8BIT,
        .data = &val,
        .data_size = 1,
        .timeout_ms = ES8311_I2C_TIMEOUT_MS,
    };

    return bk_i2c_memory_write(ES8311_I2C_ID, &param);
}

/*
 * 读 ES8311 寄存器。
 * reg：寄存器地址；val：输出读取值。
 * 返回 BK_OK 成功，其他值表示 I2C 通信失败。
 */
bk_err_t es8311_read_reg(uint8_t reg, uint8_t *val)
{
    i2c_mem_param_t param = {
        .dev_addr = s_i2c_addr,
        .mem_addr = reg,
        .mem_addr_size = I2C_MEM_ADDR_SIZE_8BIT,
        .data = val,
        .data_size = 1,
        .timeout_ms = ES8311_I2C_TIMEOUT_MS,
    };

    if (!val)
        return BK_ERR_PARAM;

    return bk_i2c_memory_read(ES8311_I2C_ID, &param);
}

/*
 * 对 ES8311 寄存器做读-改-写。
 * reg：寄存器地址；mask：参与修改的位；val：这些位的新值（掩码外保持原值）。
 * 返回 BK_OK 成功，其他值表示 I2C 通信失败。
 */
bk_err_t es8311_update_reg(uint8_t reg, uint8_t mask, uint8_t val)
{
    uint8_t old;
    bk_err_t ret;

    ret = es8311_read_reg(reg, &old);
    if (ret != BK_OK)
        return ret;

    old = (uint8_t)((old & (uint8_t)~mask) | (val & mask));
    return es8311_write_reg(reg, old);
}

/*
 * 探测 ES8311 I2C 地址：依次尝试 CE=0(0x18) 和 CE=1(0x19)，
 * 读芯片 ID 0xFD/0xFE 确认设备在线。
 * 返回 BK_OK 成功，BK_FAIL 表示没有找到 ES8311。
 * 副作用：成功后更新静态变量 s_i2c_addr。
 */
static bk_err_t es8311_probe(void)
{
    static const uint8_t addrs[] = {ES8311_I2C_ADDR_LOW, ES8311_I2C_ADDR_HIGH};
    uint8_t i, id1 = 0, id2 = 0;
    bk_err_t ret;

    for (i = 0; i < sizeof(addrs); i++) {
        s_i2c_addr = addrs[i];
        ret = es8311_read_reg(ES8311_REG_FD_CHIP_ID1, &id1);
        if (ret != BK_OK)
            continue;
        ret = es8311_read_reg(ES8311_REG_FE_CHIP_ID2, &id2);
        if (ret != BK_OK)
            continue;
        if (id1 == 0x83 && id2 == 0x11) {
            BK_LOGI(TAG, "probe ok: addr=0x%02x id=0x%02x%02x\n",
                    (unsigned int)s_i2c_addr, id1, id2);
            return BK_OK;
        }
    }

    BK_LOGE(TAG, "ES8311 not found (try 0x18/0x19), check P42/P43 and power\n");
    return BK_FAIL;
}

/*
 * 批量写寄存器表，遇到第一次失败立即返回。
 * list/count：寄存器-值表及条目数。
 * 返回 BK_OK 成功，其他值表示 I2C 写入失败。
 */
static bk_err_t es8311_write_list(const es8311_reg_pair_t *list, uint32_t count)
{
    uint32_t i;
    bk_err_t ret;

    for (i = 0; i < count; i++) {
        ret = es8311_write_reg(list[i].reg, list[i].val);
        if (ret != BK_OK) {
            BK_LOGE(TAG, "write reg 0x%02x=0x%02x failed, ret=%d\n",
                    (unsigned int)list[i].reg, (unsigned int)list[i].val, ret);
            return ret;
        }
    }
    return BK_OK;
}

/*
 * 初始化 ES8311 基础通路（I2S slave、16kHz/16bit、ADC+DAC 同时使能）。
 * 返回 BK_OK 成功，其他值表示 I2C 配置失败。
 * 副作用：配置 ES8311 时钟、SDP 格式、PGA/ADC/DAC 及音量，默认关闭内部 ADC->DAC。
 */
static bk_err_t es8311_codec_init(void)
{
    /* 上电初始化序列：复位/电源、时钟管理器、ADC/DAC 基本参数 */
    static const es8311_reg_pair_t init_seq[] = {
        {ES8311_REG0D_SYS_POWER, 0xFA},       // 先进入安全掉电状态，等待电源稳定
        {ES8311_REG44_GPIO_LOOPBACK, 0x08},   // 增强 I2C 抗干扰，写两次覆盖首次写入异常
        {ES8311_REG44_GPIO_LOOPBACK, 0x08},
        {ES8311_REG01_CLK_MANAGER, 0x30},     // 开启内部时钟模块
        {ES8311_REG02_CLK_DIV, 0x00},
        {ES8311_REG03_ADC_OSR, 0x10},
        {ES8311_REG16_ADC_SCALE, 0x24},
        {ES8311_REG04_DAC_OSR, 0x10},
        {ES8311_REG05_CLK_DIV, 0x00},
        {0x0B, 0x00},                         // 系统寄存器
        {0x0C, 0x00},
        {0x10, 0x1F},                         // 模拟电源/参考电压配置
        {0x11, 0x7F},
    };
    /* 时钟输入源选择：bit7=0 使用 MCLK 引脚，bit7=1 使用 BCLK 倍频 */
    uint8_t clk_src = ES8311_CLK_FROM_MCLK_PIN ? 0x3F : 0xBF;
    uint8_t pre_div = ES8311_CLK_FROM_MCLK_PIN ? 0x00 : 0x18;
    bk_err_t ret;

    ret = es8311_write_list(init_seq, sizeof(init_seq) / sizeof(init_seq[0]));
    if (ret != BK_OK)
        return ret;
    rtos_delay_milliseconds(10);              // 等内部电源和数字复位稳定 10ms

    /* 启动数字部分，ES8311 工作在 I2S slave（bit6=0），由 BK7258 输出 BCLK/LRCK */
    ret = es8311_write_reg(ES8311_REG00_RESET, 0x80);
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG00_RESET, 0x80);
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG01_CLK_MANAGER, clk_src);
    if (ret == BK_OK)
        ret = es8311_update_reg(ES8311_REG06_BCLK_DIV, 0x20, 0x00);  // BCLK 不反相
    static const es8311_reg_pair_t adc_seq[] = {
        {0x13, 0x10},                         // 输出级配置
        {ES8311_REG1B_ADC_HPF_S1, 0x0A},      // ADC 高通/自动静音阈值
        {ES8311_REG1C_ADC_EQ_HPF, 0x6A},      // ADC EQ/HPF 参数
    };
    if (ret == BK_OK)
        ret = es8311_write_list(adc_seq, sizeof(adc_seq) / sizeof(adc_seq[0]));
    if (ret != BK_OK)
        return ret;

    /*
     * 16kHz/16bit、MCLK=4.096MHz 对应的分频：
     *   from MCLK: 4.096MHz / (1 * 1) 输出内部时钟
     *   from BCLK: BCLK=512kHz，pre_multi=x8 得到 DIG_MCLK=4.096MHz
     */
    ret = es8311_write_reg(ES8311_REG02_CLK_DIV, pre_div);
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG05_CLK_DIV, 0x00);    // adc_div=1, dac_div=1
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG03_ADC_OSR, 0x10);    // fs_mode=0, adc_osr=0x10
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG04_DAC_OSR, 0x20);    // dac_osr=0x20
    if (ret == BK_OK)
        ret = es8311_update_reg(ES8311_REG07_LRCK_H, 0xC0, 0x00);
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG08_LRCK_L, 0xFF);     // lrck_div=0xFF
    if (ret == BK_OK)
        ret = es8311_update_reg(ES8311_REG06_BCLK_DIV, 0x1F, 0x03); // bclk_div=4
    if (ret != BK_OK)
        return ret;

    /* SDP 格式：I2S 标准格式、16bit 字长（0x0C = WL 16bit + I2S） */
    static const es8311_reg_pair_t fmt_seq[] = {
        {ES8311_REG09_SDP_IN, 0x0C},          // DAC I2S 输入 16bit
        {ES8311_REG0A_SDP_OUT, 0x0C},         // ADC I2S 输出 16bit
        {ES8311_REG00_RESET, 0x80},           // CSM_ON，保持 slave 模式
        {ES8311_REG09_SDP_IN, 0x0C},
        {ES8311_REG0A_SDP_OUT, 0x0C},
        {ES8311_REG17_ADC_VOLUME, 0xBF},      // ADC 音量约 0dB
        {ES8311_REG0E_SYS_POWER, 0x02},       // 打开 ADC 模拟通路
        {ES8311_REG12_DAC_ENABLE, 0x00},      // 打开 DAC
        // 模拟 MIC1P-MIC1N，PGA 增益由宏配置；默认 18dB，避免和喇叭形成啸叫
        {ES8311_REG14_MIC_GAIN, (uint8_t)(0x10 | ES8311_PGA_GAIN_SETTING)},
        {ES8311_REG0D_SYS_POWER, 0x01},       // 系统上电
        {ES8311_REG15_ADC_RAMP, 0x40},        // ADC 斜坡速率
        {ES8311_REG37_DAC_RAMP, 0x08},        // DAC 斜坡速率
        {ES8311_REG45_GP_CTRL, 0x00},
        {ES8311_REG32_DAC_VOLUME, ES8311_DAC_VOLUME_SETTING},  // DAC 数字音量，默认约 -4dB
    };
    ret = es8311_write_list(fmt_seq, sizeof(fmt_seq) / sizeof(fmt_seq[0]));
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG01_CLK_MANAGER, clk_src);  // 再次确认时钟输入源
    if (ret != BK_OK)
        return ret;

    ret = es8311_update_reg(ES8311_REG31_DAC_MUTE, 0x60, 0x00);  // 解除 DAC 静音
    if (ret != BK_OK)
        return ret;

    /* 方式 1 默认关闭 ADC->DAC 内部直通，音频数据必须经过 BK7258 I2S 转发 */
    ret = es8311_update_reg(ES8311_REG44_GPIO_LOOPBACK, ES8311_REG_BIT_ADC2DAC, 0x00);
    if (ret != BK_OK)
        return ret;

    s_codec_ready = true;
    BK_LOGI(TAG, "codec init ok: 16kHz/16bit/I2S, clk=%s\n",
            ES8311_CLK_FROM_MCLK_PIN ? "MCLK pin" : "BCLK*8");
    return BK_OK;
}

/* ---------------- BK7258 I2S group0 全双工 ---------------- */

/*
 * 初始化 group0 全双工 I2S：P6=SCLK、P7=LRCK、P8=RX(DIN)、P9=TX(DOUT)、P28=MCLK。
 * 16bit slot、16R16L 存储模式，每个 32bit 字打包一帧 L/R。
 * 返回 BK_OK 成功，其他值失败。
 * 副作用：分配 TX/RX DMA 环形缓冲并占用上述 GPIO。
 */
static bk_err_t es8311_i2s_init(void)
{
    i2s_config_t cfg = DEFAULT_I2S_CONFIG();
    bk_err_t ret;

    ret = bk_i2s_driver_init();     // 打开 AUDP_I2S 电源、时钟和 APLL
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s driver init failed, ret=%d\n", ret);
        return ret;
    }

    bk_i2s_select_group(ES8311_I2S_GROUP);

    cfg.role = I2S_ROLE_MASTER;                     // BK7258 输出 BCLK/LRCK，ES8311 做 slave
    cfg.work_mode = I2S_WORK_MODE_I2S;              // 标准 I2S（Philips）格式
    cfg.lrck_invert = I2S_LRCK_INVERT_DISABLE;
    cfg.sck_invert = I2S_SCK_INVERT_DISABLE;
    cfg.lsb_first_en = I2S_LSB_FIRST_DISABLE;       // MSB first，标准 I2S
    cfg.data_length = 16;                           // 16bit slot，与 ES8311 0x0C 配置一致
    cfg.pcm_chl_num = 2;                            // 立体声帧（ES8311 单声道数据在左右槽重复）
    cfg.store_mode = I2S_LRCOM_STORE_16R16L;        // 一个 32bit FIFO 字打包 L/R 两槽
    cfg.samp_rate = ES8311_SAMPLE_RATE;             // 16kHz

    ret = bk_i2s_init(ES8311_I2S_GROUP, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s group0 init failed, ret=%d\n", ret);
        return ret;
    }

    ret = bk_i2s_chl_init(I2S_CHANNEL_1, I2S_TXRX_TYPE_TX, ES8311_TX_DMA_SIZE, NULL, &s_tx_rb);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s tx channel init failed, ret=%d\n", ret);
        bk_i2s_select_group(ES8311_I2S_GROUP);
        bk_i2s_deinit();
        s_tx_rb = NULL;
        return ret;
    }

    ret = bk_i2s_chl_init(I2S_CHANNEL_1, I2S_TXRX_TYPE_RX, ES8311_RX_DMA_SIZE, NULL, &s_rx_rb);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s rx channel init failed, ret=%d\n", ret);
        bk_i2s_select_group(ES8311_I2S_GROUP);
        bk_i2s_deinit();
        s_tx_rb = NULL;
        s_rx_rb = NULL;
        return ret;
    }

    BK_LOGI(TAG, "i2s group0 init ok: P6=SCLK P7=LRCK P8=DOUT P9=DIN P28=MCLK, 16kHz/16bit\n");
    return BK_OK;
}

/*
 * 启动 group0 全双工 I2S，启动前预填一小段 TX 静音避免开头杂音。
 * 返回 BK_OK 成功，其他值失败。
 */
static bk_err_t es8311_i2s_start(void)
{
    uint32_t written = 0;
    bk_err_t ret;

    if (!s_tx_rb || !s_rx_rb)
        return BK_FAIL;

    memset(s_tx_pack, 0, sizeof(s_tx_pack));
    bk_i2s_select_group(ES8311_I2S_GROUP);

    while (written < ES8311_TX_PREFILL_BYTES) {
        uint32_t bytes = ES8311_TX_PREFILL_BYTES - written;
        uint32_t w;
        if (bytes > sizeof(s_tx_pack))
            bytes = sizeof(s_tx_pack);
        w = ring_buffer_write(s_tx_rb, (uint8_t *)s_tx_pack, bytes);
        if (w == 0)
            break;
        written += w;
    }

    ret = bk_i2s_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s start failed, ret=%d\n", ret);
        return ret;
    }

    BK_LOGI(TAG, "i2s start ok: TX prefill=%u bytes\n", (unsigned int)written);
    s_i2s_ready = true;
    return BK_OK;
}

/*
 * 读取 I2S RX：从环形缓冲取出 32bit 立体声槽，取低 16bit 作为单声道样本。
 * pcm：输出缓冲；max_frames：最多帧数。
 * 返回实际读取帧数，0 表示当前没有数据（非阻塞）。
 */
uint32_t es8311_i2s_read_mono(int16_t *pcm, uint32_t max_frames)
{
    uint32_t fill, frames, bytes, i;
    uint32_t read_bytes;

    if (!s_rx_rb || !pcm || max_frames == 0)
        return 0;

    fill = ring_buffer_get_fill_size(s_rx_rb);
    frames = fill / 4;                       // 每个 32bit 字是一帧立体声
    if (frames > max_frames)
        frames = max_frames;
    if (frames > (sizeof(s_i2s_words) / sizeof(s_i2s_words[0])))
        frames = sizeof(s_i2s_words) / sizeof(s_i2s_words[0]);
    if (frames == 0)
        return 0;

    bytes = frames * 4;
    read_bytes = ring_buffer_read(s_rx_rb, (uint8_t *)s_i2s_words, bytes);
    frames = read_bytes / 4;

    /* ES8311 ADCDAT_SEL=0 时左右槽都是同一路 ADC 数据，取低 16bit 即可 */
    for (i = 0; i < frames; i++)
        pcm[i] = (int16_t)(s_i2s_words[i] & 0xFFFF);

    return frames;
}

/*
 * 写 I2S TX：把 16bit 单声道样本复制到左右声道，打包成 16R16L 的 32bit 字。
 * pcm：输入单声道 PCM；frames：帧数。
 * 返回实际写入帧数；TX 缓冲满时可能提前返回，不阻塞主循环。
 */
uint32_t es8311_i2s_write_mono(const int16_t *pcm, uint32_t frames)
{
    uint32_t done = 0;
    uint32_t w;

    if (!s_tx_rb || !pcm)
        return 0;

    bk_i2s_select_group(ES8311_I2S_GROUP);

    while (done < frames) {
        uint32_t chunk = frames - done;
        uint32_t i;
        if (chunk > (sizeof(s_tx_pack) / sizeof(s_tx_pack[0])))
            chunk = sizeof(s_tx_pack) / sizeof(s_tx_pack[0]);

        for (i = 0; i < chunk; i++) {
            uint16_t s = (uint16_t)pcm[done + i];
            s_tx_pack[i] = ((uint32_t)s << 16) | (uint32_t)s;   // 高16=R，低16=L
        }

        w = ring_buffer_write(s_tx_rb, (uint8_t *)s_tx_pack, chunk * 4);
        if (w == 0)
            break;                          // TX 已满，丢弃剩余数据以保持实时性
        done += w / 4;
    }

    return done;
}

/*
 * 向 I2S TX 写静音帧，用于方式 2 维持 I2S 时钟输出。
 * frames：要写入的帧数。
 */
void es8311_i2s_write_silence(uint32_t frames)
{
    uint32_t done = 0;
    uint32_t w;

    if (!s_tx_rb)
        return;

    bk_i2s_select_group(ES8311_I2S_GROUP);
    memset(s_tx_pack, 0, sizeof(s_tx_pack));

    while (done < frames) {
        uint32_t chunk = frames - done;
        if (chunk > (sizeof(s_tx_pack) / sizeof(s_tx_pack[0])))
            chunk = sizeof(s_tx_pack) / sizeof(s_tx_pack[0]);

        w = ring_buffer_write(s_tx_rb, (uint8_t *)s_tx_pack, chunk * 4);
        if (w == 0)
            break;
        done += w / 4;
    }
}

/*
 * 丢弃 I2S RX 环形缓冲数据，避免 RX DMA 因缓冲满长期停住。
 * 方式 2 不使用 MCU 转发，只读出丢弃以保持 RX 通路流动。
 */
void es8311_i2s_discard_rx(void)
{
    uint32_t fill, frames, bytes;

    if (!s_rx_rb)
        return;

    fill = ring_buffer_get_fill_size(s_rx_rb);
    frames = fill / 4;
    if (frames > (sizeof(s_i2s_words) / sizeof(s_i2s_words[0])))
        frames = sizeof(s_i2s_words) / sizeof(s_i2s_words[0]);
    if (frames == 0)
        return;

    bytes = frames * 4;
    ring_buffer_read(s_rx_rb, (uint8_t *)s_i2s_words, bytes);
}

/* ---------------- 方式 1：MCU 软件转发回环 ---------------- */

/*
 * 进入方式 1：清除 ES8311 ADC2DAC_SEL，使 ADC/DAC 只走 I2S 数据通路。
 * 返回 BK_OK 成功，其他值表示寄存器写入失败。
 */
bk_err_t es8311_mode1_enter(void)
{
    bk_err_t ret;

    if (!s_codec_ready)
        return BK_FAIL;

    ret = es8311_update_reg(ES8311_REG44_GPIO_LOOPBACK, ES8311_REG_BIT_ADC2DAC, 0x00);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "mode1 enter failed, ret=%d\n", ret);
        return ret;
    }

    // 方式 2 可能改低过 PGA/DAC 增益，切回方式 1 时恢复默认配置
    ret = es8311_write_reg(ES8311_REG14_MIC_GAIN,
                           (uint8_t)(0x10 | ES8311_PGA_GAIN_SETTING));
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG32_DAC_VOLUME, ES8311_DAC_VOLUME_SETTING);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "mode1 restore gain failed, ret=%d\n", ret);
        return ret;
    }

    dsp_reset();    // 切换回方式 1 时清空旧的啸叫检测和滤波器状态

    BK_LOGI(TAG, "mode_1 active: MIC->ES8311->I2S RX->MCU(AFC DSP)->I2S TX->ES8311->NS4150B\n");
    return BK_OK;
}

/*
 * 方式 1 单次处理：从 I2S RX 读取 PCM，经 MCU 缓冲后写回 I2S TX。
 * 非阻塞，每 5ms 调用一次即可维持 16kHz 实时转发。
 */
void es8311_mode1_process(void)
{
    uint32_t frames;

    /*
     * 一次循环把当前 RX 环形缓冲里已有的数据全部搬完：
     * 每 5ms 16kHz 会产生约 80 帧，单次只读 64 帧会留下积压并导致 TX 断流。
     */
    while (1) {
        frames = es8311_i2s_read_mono(s_mode1_pcm, sizeof(s_mode1_pcm) / sizeof(s_mode1_pcm[0]));
        if (frames == 0)
            break;

        // 方式 1 的音频经过 MCU，可在这里做自适应陷波防啸叫和软限幅
        dsp_process(s_mode1_pcm, frames);
        es8311_i2s_write_mono(s_mode1_pcm, frames);
    }
}

/* ---------------- 公共初始化/反初始化 ---------------- */

/*
 * 查询 codec 和 I2S 是否都已初始化成功。
 * 返回 true 已就绪，false 未就绪。
 */
bool es8311_is_ready(void)
{
    return s_codec_ready && s_i2s_ready;
}

/*
 * 初始化整个测试通路：
 *   I2C1 -> 探测 ES8311 -> 配置 ES8311 -> 配置并启动 BK I2S group0。
 * 返回 BK_OK 成功，其他值失败。
 * 副作用：占用 P6/P7/P8/P9/P28/P42/P43 以及 I2C1、I2S group0。
 */
bk_err_t es8311_init(void)
{
    bk_err_t ret;

    ret = es8311_i2c_init();
    if (ret != BK_OK)
        return ret;

    ret = es8311_probe();
    if (ret != BK_OK)
        goto fail_i2c;

    ret = es8311_codec_init();
    if (ret != BK_OK)
        goto fail_i2c;

    dsp_init(ES8311_SAMPLE_HZ);

    ret = es8311_i2s_init();
    if (ret != BK_OK)
        goto fail_i2c;

    ret = es8311_i2s_start();
    if (ret != BK_OK)
        goto fail_i2s;

    return BK_OK;

fail_i2s:
    bk_i2s_select_group(ES8311_I2S_GROUP);
    bk_i2s_stop();
    bk_i2s_deinit();
fail_i2c:
    if (s_i2c_ready) {
        /*
         * 只反初始化实际用到的 I2C1，不能调用 bk_i2c_driver_deinit()：
         * SDK 的 driver_deinit 会遍历所有 I2C 并释放未初始化的信号量，
         * 低于 RTOS 断言（vQueueDelete）导致 MCU 反复重启刷日志。
         */
        bk_i2c_deinit(ES8311_I2C_ID);
        s_i2c_ready = false;
    }
    s_i2s_ready = false;
    return ret;
}

/*
 * 反初始化 I2S 与 I2C，释放本模块占用的硬件资源。
 * 调用者需保证主循环已停止调用模式处理函数。
 */
void es8311_deinit(void)
{
    if (s_i2s_ready) {
        bk_i2s_select_group(ES8311_I2S_GROUP);
        bk_i2s_stop();
        bk_i2s_deinit();
        bk_i2s_driver_deinit();
        s_tx_rb = NULL;
        s_rx_rb = NULL;
        s_i2s_ready = false;
    }

    if (s_i2c_ready) {
        bk_i2c_deinit(ES8311_I2C_ID);
        s_i2c_ready = false;
    }
    s_codec_ready = false;
}
