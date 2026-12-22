/*
 * ES8311 + NS4150B 蓝牙播放输出模块
 *
 * 数据流：
 *   手机 A2DP SBC -> BK7258 解码得到 16bit PCM
 *     -> es8311_write_pcm() 打包到 I2S group0 TX (P6=SCLK, P7=LRCK, P9=DIN)
 *     -> ES8311 DAC -> NS4150B -> 喇叭
 *
 * 本文件只保留蓝牙播放需要的 DAC 播放通路：
 *   - 不使用 ES8311 麦克风/ADC、PGA 输入、P8 DOUT、I2S RX 和 DSP 回环；
 *   - I2C1 用来配置 ES8311 寄存器，I2S group0 只开 TX 通道；
 *   - 采样率由 A2DP 协商结果动态设置，支持 44.1kHz/48kHz 等。
 *
 * 设计参考 ES8311+NS4150B 测试工程中已经验证过的寄存器序列，
 * 只删除 ADC/麦克风相关配置，保留 DAC 时钟、电源、格式和输出配置。
 */

#include "es8311.h"
#include "bluetooth_player_config.h"

#include <stddef.h>
#include <string.h>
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

/* ES8311 常用寄存器地址，数值来自数据手册/参考驱动 */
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
#define ES8311_REG0D_SYS_POWER          0x0D
#define ES8311_REG12_DAC_ENABLE         0x12
#define ES8311_REG31_DAC_MUTE           0x31
#define ES8311_REG32_DAC_VOLUME         0x32
#define ES8311_REG37_DAC_RAMP           0x37
#define ES8311_REG44_GPIO_LOOPBACK      0x44    // bit7=ADC2DAC_SEL
#define ES8311_REG45_GP_CTRL            0x45
#define ES8311_REG_BIT_ADC2DAC          0x80    // 0x44 bit7：ADC 内部直通 DAC
#define ES8311_REG_FD_CHIP_ID1          0xFD    // 读回应为 0x83
#define ES8311_REG_FE_CHIP_ID2          0xFE    // 读回应为 0x11

/* I2S group0 与 ES8311+NS4150B 接线一致：P6=SCLK P7=LRCK P9=DIN P28=MCLK */
#define ES8311_I2S_GROUP                I2S_GPIO_GROUP_0
/* TX DMA 环形缓冲 16384 字节，44.1kHz 下约 93ms 余量，用于吸收蓝牙包抖动 */
#define ES8311_TX_DMA_SIZE              16384
/* 每次打包 64 帧，限制单次临时缓冲和写环形缓冲的粒度 */
#define ES8311_TX_CHUNK_FRAMES          64
/* 一帧立体声打包成一个 32bit 字 */
#define ES8311_TX_FRAME_BYTES           4
/* 启动前预填满静音，避免 DMA 一开始取到未初始化内存产生爆音 */
#define ES8311_TX_PREFILL_BYTES         2048

/*
 * 是否使用 P28 输出的外部 MCLK 给 ES8311。
 * 0：ES8311 由输入 BCLK 倍频得到内部时钟（BCLK*8 = 256*fs），不依赖 P28；
 * 1：使用 MCLK 引脚（P28），需要 BK7258 输出对应采样率的 256*fs。
 * 默认保持 0，与已验证的 ES8311+NS4150B 工程一致。
 */
#define ES8311_CLK_FROM_MCLK_PIN        0

typedef struct {
    uint8_t reg;
    uint8_t val;
} es8311_reg_pair_t;

static uint8_t s_i2c_addr = ES8311_I2C_ADDR_LOW;  // 探测成功后实际使用的 7bit 地址
static bool s_i2c_ready;                        // I2C1 与 P42/P43 是否已初始化
static bool s_codec_ready;                      // ES8311 DAC 寄存器是否已配置
static bool s_i2s_driver_ready;                 // I2S 公共时钟/APLL/电源是否已初始化
static bool s_opened;                           // 当前 I2S TX 是否已打开

static RingBufferContext *s_tx_rb;              // group0 TX 环形缓冲
static uint32_t s_pack_buf[ES8311_TX_CHUNK_FRAMES]; // 16R16L 打包临时缓冲
static uint8_t s_volume = DEFAULT_A2DP_VOLUME;  // AVRCP 音量 0~127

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
     * 工程开启了 CONFIG_GPIO_DEFAULT_SET_SUPPORT，P42/P43 默认被 GPIO 默认
     * 配置占为 LCD_G2/LCD_B7，gpio_dev_map 在引脚已占用时会直接失败，
     * 所以必须先 unmap 再 map。unmap 时 SDK 会打印一次 "gpio is used"
     * 警告，这是预期提示，不影响功能。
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
 * 副作用：阻塞等待 I2C 传输完成。
 */
static bk_err_t es8311_write_reg(uint8_t reg, uint8_t val)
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
 * 副作用：阻塞等待 I2C 传输完成。
 */
static bk_err_t es8311_read_reg(uint8_t reg, uint8_t *val)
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
static bk_err_t es8311_update_reg(uint8_t reg, uint8_t mask, uint8_t val)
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
 * 初始化 ES8311 DAC 播放通路（I2S slave、16bit I2S、不使用 ADC/麦克风）。
 * 返回 BK_OK 成功，其他值表示 I2C 配置失败。
 * 副作用：配置 ES8311 时钟、DAC 格式、DAC 电源和音量，关闭内部 ADC->DAC 直通。
 */
static bk_err_t es8311_codec_init(void)
{
    static const es8311_reg_pair_t init_seq[] = {
        {0x0D, 0xFA},                         // 先进入安全掉电状态，等待电源稳定
        {ES8311_REG44_GPIO_LOOPBACK, 0x08},   // 增强 I2C 抗干扰，写两次覆盖首次写入异常
        {ES8311_REG44_GPIO_LOOPBACK, 0x08},
        {ES8311_REG01_CLK_MANAGER, 0x30},     // 开启内部时钟模块
        {ES8311_REG02_CLK_DIV, 0x00},
        {ES8311_REG03_ADC_OSR, 0x10},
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
    if (ret != BK_OK)
        return ret;

    /*
     * 时钟设置：
     *   BCLK = 32 * fs（16bit 立体声），pre_multi=x8 后 DIG_MCLK = 256 * fs，
     *   因此同一套分频寄存器可以适配 44.1kHz/48kHz 等不同播放采样率；
     *   采样率由 BK7258 I2S 主机输出的 BCLK/LRCK 决定，ES8311 跟随 slave 时钟。
     */
    ret = es8311_write_reg(ES8311_REG02_CLK_DIV, pre_div);
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG05_CLK_DIV, 0x00);    // adc_div=1, dac_div=1
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG03_ADC_OSR, 0x10);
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

    /* DAC I2S 输入格式、电源和输出配置，不配置麦克风/PGA/ADC */
    static const es8311_reg_pair_t dac_seq[] = {
        {ES8311_REG09_SDP_IN, 0x0C},          // DAC I2S 输入：标准 I2S、16bit
        {ES8311_REG00_RESET, 0x80},           // CSM_ON，保持 slave 模式
        {ES8311_REG09_SDP_IN, 0x0C},          // 重复写一次确保生效
        {ES8311_REG12_DAC_ENABLE, 0x00},      // 打开 DAC 电源
        {ES8311_REG0D_SYS_POWER, 0x01},       // 系统上电
        {ES8311_REG37_DAC_RAMP, 0x08},        // DAC 斜坡速率
        {ES8311_REG45_GP_CTRL, 0x00},
        {ES8311_REG32_DAC_VOLUME, 0xBF},      // DAC 硬件音量 0dB，音量统一由软件缩放
    };
    ret = es8311_write_list(dac_seq, sizeof(dac_seq) / sizeof(dac_seq[0]));
    if (ret == BK_OK)
        ret = es8311_write_reg(ES8311_REG01_CLK_MANAGER, clk_src);  // 再次确认时钟输入源
    if (ret != BK_OK)
        return ret;

    ret = es8311_update_reg(ES8311_REG31_DAC_MUTE, 0x60, 0x00);  // 解除 DAC 静音
    if (ret != BK_OK)
        return ret;

    /* 关闭芯片内部 ADC->DAC 直通，DAC 只播放 BK7258 I2S DIN 数据 */
    ret = es8311_update_reg(ES8311_REG44_GPIO_LOOPBACK, ES8311_REG_BIT_ADC2DAC, 0x00);
    if (ret != BK_OK)
        return ret;

    s_codec_ready = true;
    BK_LOGI(TAG, "codec init ok: DAC only, 16bit/I2S, clk=%s\n",
            ES8311_CLK_FROM_MCLK_PIN ? "MCLK pin" : "BCLK*8");
    return BK_OK;
}

/* ---------------- BK7258 I2S group0 TX ---------------- */

/*
 * 将采样率 Hz 转换为 SDK I2S 枚举值。
 * rate：采样率，单位 Hz；返回值：对应的 i2s_samp_rate_t。
 * 不在支持列表时回退到 44100Hz 并打印警告。
 */
static i2s_samp_rate_t es8311_rate_to_enum(uint32_t rate)
{
    switch (rate) {
    case 8000:
        return I2S_SAMP_RATE_8000;
    case 11025:
        return I2S_SAMP_RATE_11025;
    case 12000:
        return I2S_SAMP_RATE_12000;
    case 16000:
        return I2S_SAMP_RATE_16000;
    case 22050:
        return I2S_SAMP_RATE_22050;
    case 24000:
        return I2S_SAMP_RATE_24000;
    case 32000:
        return I2S_SAMP_RATE_32000;
    case 44100:
        return I2S_SAMP_RATE_44100;
    case 48000:
        return I2S_SAMP_RATE_48000;
    case 88200:
        return I2S_SAMP_RATE_88200;
    case 96000:
        return I2S_SAMP_RATE_96000;
    default:
        BK_LOGW(TAG, "unsupported rate %u, fallback 44100Hz\n", (unsigned int)rate);
        return I2S_SAMP_RATE_44100;
    }
}

/*
 * 打开 I2S group0 TX 并启动发送。
 * sample_rate：采样率 Hz。
 * 返回 BK_OK 成功；失败时已回滚本次 I2S 初始化。
 * 副作用：占用 P6/P7/P9（SDK 同时映射同组 P8/P28），启动 TX DMA。
 */
static bk_err_t es8311_i2s_open(uint32_t sample_rate)
{
    static uint32_t silence[ES8311_TX_CHUNK_FRAMES];   // 全 0 静音帧，放在 BSS
    i2s_config_t cfg = DEFAULT_I2S_CONFIG();
    bk_err_t ret;
    uint32_t written = 0;

    // 必须先初始化 I2S 公共驱动：打开 AUDP_I2S 电源、选择并启动 APLL、
    // 打开 I2S 模块时钟；缺少这一步 TX 寄存器看似成功但 DMA 不会消费数据。
    if (!s_i2s_driver_ready) {
        ret = bk_i2s_driver_init();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "i2s driver init failed, ret=%d\n", ret);
            return ret;
        }
        s_i2s_driver_ready = true;
    }

    bk_i2s_select_group(ES8311_I2S_GROUP);

    cfg.role = I2S_ROLE_MASTER;                     // BK7258 输出 BCLK/LRCK，ES8311 做 slave
    cfg.work_mode = I2S_WORK_MODE_I2S;              // 标准 I2S（Philips）格式
    cfg.lrck_invert = I2S_LRCK_INVERT_DISABLE;
    cfg.sck_invert = I2S_SCK_INVERT_DISABLE;
    cfg.lsb_first_en = I2S_LSB_FIRST_DISABLE;       // MSB first，标准 I2S
    cfg.data_length = 16;                           // 16bit slot，与 ES8311 0x0C 一致
    cfg.pcm_chl_num = 2;                            // 立体声帧（单声道样本复制到左右槽）
    cfg.store_mode = I2S_LRCOM_STORE_16R16L;        // 32bit FIFO 字 = {R[15:0], L[15:0]}
    cfg.samp_rate = es8311_rate_to_enum(sample_rate);

    ret = bk_i2s_init(ES8311_I2S_GROUP, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s group0 init failed, ret=%d\n", ret);
        return ret;
    }

    ret = bk_i2s_chl_init(I2S_CHANNEL_1, I2S_TXRX_TYPE_TX,
                          ES8311_TX_DMA_SIZE, NULL, &s_tx_rb);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s tx channel init failed, ret=%d\n", ret);
        bk_i2s_select_group(ES8311_I2S_GROUP);
        bk_i2s_deinit();
        s_tx_rb = NULL;
        return ret;
    }

    // 启动前预填静音，避免 DMA 一开始取到未初始化内存产生爆音
    while (written < ES8311_TX_PREFILL_BYTES) {
        uint32_t bytes = ES8311_TX_PREFILL_BYTES - written;
        uint32_t w;

        if (bytes > sizeof(silence))
            bytes = sizeof(silence);
        w = ring_buffer_write(s_tx_rb, (uint8_t *)silence, bytes);
        if (w == 0)
            break;
        written += w;
    }

    ret = bk_i2s_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "i2s start failed, ret=%d\n", ret);
        bk_i2s_select_group(ES8311_I2S_GROUP);
        bk_i2s_deinit();
        s_tx_rb = NULL;
        return ret;
    }

    s_opened = true;
    BK_LOGI(TAG, "open ok: %uHz stereo 16bit, prefill=%u bytes\n",
            (unsigned int)sample_rate, (unsigned int)written);
    return BK_OK;
}

/*
 * 有符号 16bit 饱和截断，防止软件音量缩放后溢出回绕。
 * v：32bit 中间样本值；返回值：限制到 [-32768, 32767] 的 16bit 值。
 */
static int16_t clamp16(int32_t v)
{
    if (v > 32767)
        return 32767;
    if (v < -32768)
        return -32768;
    return (int16_t)v;
}

/* ---------------- 对外接口 ---------------- */

/*
 * 初始化 ES8311 并打开 I2S TX。
 * sample_rate：A2DP 协商得到的采样率 Hz。
 * 返回 BK_OK 成功，其他值失败；失败时已回滚本次占用的资源。
 * 副作用：首次调用初始化 I2C1、探测并配置 ES8311，然后启动 I2S TX。
 */
bk_err_t es8311_open(uint32_t sample_rate)
{
    bk_err_t ret;

    // 采样率切换时先关闭旧 I2S，避免残留配置和 DMA 数据
    es8311_close();

    if (!s_codec_ready) {
        ret = es8311_i2c_init();
        if (ret != BK_OK)
            return ret;

        ret = es8311_probe();
        if (ret != BK_OK)
            goto fail_i2c;

        ret = es8311_codec_init();
        if (ret != BK_OK)
            goto fail_i2c;
    }

    ret = es8311_i2s_open(sample_rate);
    if (ret != BK_OK) {
        s_opened = false;
        return ret;
    }

    return BK_OK;

fail_i2c:
    if (s_i2c_ready) {
        /*
         * 只反初始化实际用到的 I2C1，不能调用 bk_i2c_driver_deinit()：
         * SDK 的 driver_deinit 会遍历所有 I2C 并释放未初始化的信号量，
         * 触发 RTOS vQueueDelete 断言导致反复重启。
         */
        bk_i2c_deinit(ES8311_I2C_ID);
        s_i2c_ready = false;
    }
    s_codec_ready = false;
    return ret;
}

/*
 * 关闭 ES8311 播放输出。
 * 副作用：停止并反初始化 I2S group0 TX；保留 ES8311/I2C 配置，
 * 下次 open 时只需按新采样率重建 I2S。
 */
void es8311_close(void)
{
    if (!s_opened && !s_tx_rb)
        return;

    bk_i2s_select_group(ES8311_I2S_GROUP);
    bk_i2s_stop();
    bk_i2s_deinit();
    s_tx_rb = NULL;
    s_opened = false;
}

/*
 * 设置数字音量。
 * volume：0~127，超过 127 自动截断；0 静音。
 * 返回 BK_OK。
 */
bk_err_t es8311_set_volume(uint8_t volume)
{
    if (volume > ES8311_VOLUME_MAX)
        volume = ES8311_VOLUME_MAX;
    s_volume = volume;
    return BK_OK;
}

/*
 * 写入 PCM 到 ES8311 DAC。
 * pcm：16bit 有符号样本；frames：每声道帧数；channels：1=单声道，2=立体声交错。
 * 返回值：实际写入的帧数；未打开或参数非法返回 0。
 * 副作用：TX 环形缓冲满时轮询等待 DMA 消费，每 1ms 让出一次 CPU。
 */
int es8311_write_pcm(const int16_t *pcm, uint32_t frames, uint8_t channels)
{
    uint32_t done = 0;      // 已写入的帧数

    if (!s_opened || !s_tx_rb || !pcm || channels < 1 || channels > 2)
        return 0;

    while (done < frames) {
        uint32_t n = frames - done;     // 剩余帧数
        uint32_t bytes;                 // 本次打包后的字节数
        uint32_t i;                     // 本次块内帧索引

        if (n > ES8311_TX_CHUNK_FRAMES)
            n = ES8311_TX_CHUNK_FRAMES;

        for (i = 0; i < n; i++) {
            int32_t mono;       // 混成单声道后的样本
            int32_t scaled;     // 应用数字音量后的样本
            uint16_t s;         // 最终 16bit 输出样本

            if (channels == 2) {
                // 立体声交错排列：pcm[2*i]=左声道，pcm[2*i+1]=右声道
                int32_t l = pcm[(done + i) * 2];
                int32_t r = pcm[(done + i) * 2 + 1];

                mono = (l + r) >> 1;            // ES8311/NS4150B 单喇叭，混成单声道
            } else {
                mono = pcm[done + i];
            }

            // 0~127 线性数字音量，127 为原始幅度；默认值由 DEFAULT_A2DP_VOLUME 决定
            scaled = (mono * (int32_t)s_volume) / ES8311_VOLUME_MAX;
            s = (uint16_t)clamp16(scaled);
            // 16R16L：低 16bit 左声道，高 16bit 右声道，复制同一单声道样本
            s_pack_buf[i] = ((uint32_t)s << 16) | (uint32_t)s;
        }

        bytes = n * ES8311_TX_FRAME_BYTES;

        // 环形缓冲满时等待 DMA 消费；每次让出 1ms，避免阻塞调度器
        while (ring_buffer_write(s_tx_rb, (uint8_t *)s_pack_buf, bytes) == 0)
            rtos_delay_milliseconds(1);

        done += n;
    }

    return (int)done;
}
