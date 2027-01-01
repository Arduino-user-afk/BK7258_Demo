/*
 * 240x240 ST7789 SPI 彩屏驱动（软件 SPI）
 *
 * 接线：
 *   SCL -> GPIO0, SDA(MOSI) -> GPIO1, CS -> GPIO20,
 *   DC -> GPIO41, RST -> GPIO40, BLK -> GPIO19
 *
 * 说明：BK7258 的 GPIO0/GPIO1 不支持硬件 SPI 复用，只能用 GPIO 模拟
 * SPI 时序；因此本驱动适合刷静态测试图/简单界面，高帧率场景建议
 * 改接到硬件 SPI 引脚（GPIO2/3/4）。
 */

#include <components/system.h>
#include <os/os.h>
#include <stdint.h>
#include <driver/gpio.h>
#include "gpio_driver.h"

#include "tft_lcd.h"

#define TAG "TFT_ST7789"

/* ---------- 底层 GPIO / 软件 SPI ---------- */

static inline void scl_low(void)
{
    bk_gpio_set_output_low(TFT_SCK_PIN);
}

static inline void scl_high(void)
{
    bk_gpio_set_output_high(TFT_SCK_PIN);
}

static inline void sda_write(uint8_t level)
{
    if (level)
        bk_gpio_set_output_high(TFT_MOSI_PIN);
    else
        bk_gpio_set_output_low(TFT_MOSI_PIN);
}

static inline void cs_low(void)
{
    bk_gpio_set_output_low(TFT_CS_PIN);
}

static inline void cs_high(void)
{
    bk_gpio_set_output_high(TFT_CS_PIN);
}

static inline void dc_cmd(void)
{
    bk_gpio_set_output_low(TFT_DC_PIN);
}

static inline void dc_data(void)
{
    bk_gpio_set_output_high(TFT_DC_PIN);
}

/* 初始化全部控制引脚为普通推挽输出，并先拉低背光避免上电闪屏 */
static void tft_gpio_init(void)
{
    const gpio_config_t cfg = {
        .io_mode = GPIO_OUTPUT_ENABLE,
        .pull_mode = GPIO_PULL_DISABLE,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };
    const gpio_id_t pins[] = {
        TFT_SCK_PIN, TFT_MOSI_PIN, TFT_CS_PIN,
        TFT_DC_PIN, TFT_RST_PIN, TFT_BLK_PIN,
    };

    for (int i = 0; i < (int)(sizeof(pins) / sizeof(pins[0])); i++) {
        // 先解除 LCD/I2C 等默认第二功能，再将引脚切成普通 GPIO 输出
        gpio_dev_unmap(pins[i]);
        bk_gpio_set_config(pins[i], &cfg);
        bk_gpio_set_output_low(pins[i]);
        bk_gpio_enable_output(pins[i]);
    }

    cs_high();
    dc_data();
    scl_low();
    if (TFT_BLK_ON)
        bk_gpio_set_output_low(TFT_BLK_PIN);
    else
        bk_gpio_set_output_high(TFT_BLK_PIN);
}

/* SPI 模式 0：SCK 空闲为低，上升沿采样，MSB 先发 */
static void tft_write_byte(uint8_t data)
{
    for (int i = 7; i >= 0; i--) {
        scl_low();
        sda_write((data >> i) & 0x01);
        scl_high();
    }
    scl_low();
}

/* 发送命令，可选附带参数字节 */
static void tft_cmd_data(uint8_t cmd, const uint8_t *data, uint32_t len)
{
    cs_low();
    dc_cmd();
    tft_write_byte(cmd);

    if (data && len) {
        dc_data();
        for (uint32_t i = 0; i < len; i++)
            tft_write_byte(data[i]);
    }
    cs_high();
}

static void tft_cmd(uint8_t cmd)
{
    tft_cmd_data(cmd, NULL, 0);
}

/* 开始写入显存：发送 RAMWR 后保持 CS 为低，连续写入像素数据 */
static void tft_ramwr_begin(void)
{
    cs_low();
    dc_cmd();
    tft_write_byte(0x2C);
    dc_data();
}

static void tft_ramwr_end(void)
{
    cs_high();
}

/* ---------- ST7789 显示控制 ---------- */

static void tft_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint8_t caset[4] = {
        (uint8_t)(x0 >> 8), (uint8_t)(x0 & 0xFF),
        (uint8_t)(x1 >> 8), (uint8_t)(x1 & 0xFF),
    };
    uint8_t raset[4] = {
        (uint8_t)(y0 >> 8), (uint8_t)(y0 & 0xFF),
        (uint8_t)(y1 >> 8), (uint8_t)(y1 & 0xFF),
    };

    tft_cmd_data(0x2A, caset, sizeof(caset));
    tft_cmd_data(0x2B, raset, sizeof(raset));
}

/* 连续写入相同像素，调用前需已执行 tft_ramwr_begin() */
static void tft_write_color(uint16_t color, uint32_t count)
{
    uint8_t hi = (uint8_t)(color >> 8);
    uint8_t lo = (uint8_t)(color & 0xFF);

    // ST7789 使用 RGB565 大端字节序，先发高字节
    for (uint32_t i = 0; i < count; i++) {
        tft_write_byte(hi);
        tft_write_byte(lo);
    }
}

void tft_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (x >= TFT_WIDTH || y >= TFT_HEIGHT || w == 0 || h == 0)
        return;

    if (x + w > TFT_WIDTH)
        w = TFT_WIDTH - x;
    if (y + h > TFT_HEIGHT)
        h = TFT_HEIGHT - y;

    tft_set_window(x, y, x + w - 1, y + h - 1);
    tft_ramwr_begin();
    tft_write_color(color, (uint32_t)w * h);
    tft_ramwr_end();
}

void tft_fill_screen(uint16_t color)
{
    tft_fill_rect(0, 0, TFT_WIDTH, TFT_HEIGHT, color);
}

void tft_draw_pixel(uint16_t x, uint16_t y, uint16_t color)
{
    if (x >= TFT_WIDTH || y >= TFT_HEIGHT)
        return;

    tft_set_window(x, y, x, y);
    tft_ramwr_begin();
    tft_write_color(color, 1);
    tft_ramwr_end();
}

/* 六条竖向彩条：红/绿/蓝/黄/青/紫，每条宽 40 像素 */
void tft_draw_color_bars(void)
{
    static const uint16_t colors[] = {
        0xF800, 0x07E0, 0x001F, 0xFFE0, 0x07FF, 0xF81F,
    };
    const uint16_t bar_w = TFT_WIDTH / (sizeof(colors) / sizeof(colors[0]));

    for (int i = 0; i < (int)(sizeof(colors) / sizeof(colors[0])); i++)
        tft_fill_rect(i * bar_w, 0, bar_w, TFT_HEIGHT, colors[i]);
}

void tft_init(void)
{
    static const uint8_t porctrl[] = {0x0C, 0x0C, 0x00, 0x33, 0x33};
    static const uint8_t pwctrl1[] = {0xA4, 0xA1};
    static const uint8_t pvgam[] = {
        0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F,
        0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23,
    };
    static const uint8_t nvgam[] = {
        0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F,
        0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23,
    };

    tft_gpio_init();

    // 硬件复位：RST 低电平保持 20ms，拉高后等待内部电路稳定 120ms
    bk_gpio_set_output_low(TFT_RST_PIN);
    rtos_delay_milliseconds(20);
    bk_gpio_set_output_high(TFT_RST_PIN);
    rtos_delay_milliseconds(120);

    tft_cmd(0x01);                      // SWRESET
    rtos_delay_milliseconds(150);
    tft_cmd(0x11);                      // SLPOUT
    rtos_delay_milliseconds(120);

    tft_cmd_data(0x36, (const uint8_t[]){TFT_MADCTL}, 1);   // MADCTL 方向
    tft_cmd_data(0x3A, (const uint8_t[]){0x55}, 1);         // COLMOD RGB565
    tft_cmd_data(0xB2, porctrl, sizeof(porctrl));           // PORCTRL
    tft_cmd_data(0xB7, (const uint8_t[]){0x35}, 1);         // GCTRL
    tft_cmd_data(0xBB, (const uint8_t[]){0x19}, 1);         // VCOMS
    tft_cmd_data(0xC0, (const uint8_t[]){0x2C}, 1);         // LCMCTRL
    tft_cmd_data(0xC2, (const uint8_t[]){0x01}, 1);         // VDVVRHEN
    tft_cmd_data(0xC3, (const uint8_t[]){0x12}, 1);         // VRHS
    tft_cmd_data(0xC4, (const uint8_t[]){0x20}, 1);         // VDVS
    tft_cmd_data(0xC6, (const uint8_t[]){0x0F}, 1);         // FRCTRL2 60Hz
    tft_cmd_data(0xD0, pwctrl1, sizeof(pwctrl1));           // PWCTRL1
    tft_cmd_data(0xE0, pvgam, sizeof(pvgam));               // PVGAMCTRL
    tft_cmd_data(0xE1, nvgam, sizeof(nvgam));               // NVGAMCTRL

    if (TFT_INVERT)
        tft_cmd(0x21);                  // INVON，IPS 屏常需要反显
    else
        tft_cmd(0x20);                  // INVOFF

    tft_cmd(0x13);                      // NORON
    rtos_delay_milliseconds(10);
    tft_cmd(0x29);                      // DISPON
    rtos_delay_milliseconds(100);

    // 初始化完成后再开背光，避免上电花屏
    if (TFT_BLK_ON)
        bk_gpio_set_output_high(TFT_BLK_PIN);
    else
        bk_gpio_set_output_low(TFT_BLK_PIN);
}
