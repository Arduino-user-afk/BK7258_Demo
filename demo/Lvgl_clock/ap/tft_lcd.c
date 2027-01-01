/*
 * 240x240 ST7789 SPI 彩屏驱动（软件 SPI 提速版）
 *
 * 接线：
 *   SCL -> GPIO0, SDA(MOSI) -> GPIO1, CS -> GPIO20,
 *   DC -> GPIO41, RST -> GPIO40, BLK -> GPIO19
 *
 * 说明：BK7258 的 GPIO0/GPIO1 不支持硬件 SPI 复用，只能用 GPIO 模拟 SPI。
 * 逐位调用 bk_gpio_set_output_* 全屏要 5.7s 以上，这里在引脚配置完成后
 * 缓存 SCL/MOSI 的 GPIO 配置寄存器值，逐位翻转直接写寄存器，
 * 等效时钟约 0.7MHz，全屏约 1.3s，72x96 一帧约 160ms。
 */

#include <components/system.h>
#include <os/os.h>
#include <stdint.h>
#include <driver/gpio.h>
#include <soc/soc.h>
#include "gpio_driver.h"

#include "tft_lcd.h"

#define TAG "TFT_ST7789"

/* ---------- 底层 GPIO / 软件 SPI ---------- */

/*
 * GPIO 配置寄存器位于 SOC_AON_GPIO_REG_BASE + pin*4，bit1 为输出锁存。
 * 缓存完整寄存器值后，逐位翻转只需一次 volatile 写。
 */
typedef struct {
    volatile uint32_t *reg;
    uint32_t lo;   /* 完整寄存器值，输出位 = 0 */
    uint32_t hi;   /* 完整寄存器值，输出位 = 1 */
} pin_fast_t;

static pin_fast_t s_sck;
static pin_fast_t s_mosi;

/* 缓存引脚当前配置寄存器值；调用前该引脚必须已完成输出配置 */
static void pin_bind(pin_fast_t *p, gpio_id_t pin)
{
    volatile uint32_t *reg =
        (volatile uint32_t *)(uintptr_t)(SOC_AON_GPIO_REG_BASE + ((uint32_t)pin << 2));
    uint32_t v = *reg;

    v &= ~(1u << 1);
    p->reg = reg;
    p->lo = v;
    p->hi = v | (1u << 1);
}

static inline void scl_low(void)
{
    *s_sck.reg = s_sck.lo;
}

static inline void scl_high(void)
{
    *s_sck.reg = s_sck.hi;
}

static inline void sda_write(uint8_t level)
{
    *s_mosi.reg = level ? s_mosi.hi : s_mosi.lo;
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

/*
 * 初始化全部控制引脚为普通推挽输出。
 * 顺序上先拉低 RST 和背光，让屏在其余引脚切换期间一直处于复位状态，
 * 再配置 CS/DC/SCL/MOSI 为安全空闲电平，避免引脚上电毛刺被屏当成命令。
 */
static void tft_gpio_init(void)
{
    const gpio_config_t cfg = {
        .io_mode = GPIO_OUTPUT_ENABLE,
        .pull_mode = GPIO_PULL_DISABLE,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };
    const gpio_id_t pins[] = {
        TFT_RST_PIN, TFT_BLK_PIN, TFT_CS_PIN,
        TFT_DC_PIN, TFT_SCK_PIN, TFT_MOSI_PIN,
    };

    for (int i = 0; i < (int)(sizeof(pins) / sizeof(pins[0])); i++) {
        // 先解除 LCD/I2C 等默认第二功能，再将引脚切成普通 GPIO 输出
        gpio_dev_unmap(pins[i]);
        bk_gpio_set_config(pins[i], &cfg);
        bk_gpio_set_output_low(pins[i]);
        bk_gpio_enable_output(pins[i]);
    }

    // 引脚配置完成后缓存 SCL/MOSI 寄存器，后续逐位翻转走直接写寄存器
    pin_bind(&s_sck, TFT_SCK_PIN);
    pin_bind(&s_mosi, TFT_MOSI_PIN);

    // 复位期间保持背光关闭、CS/DC 为高、SCL/MOSI 为低
    if (TFT_BLK_ON)
        bk_gpio_set_output_low(TFT_BLK_PIN);
    else
        bk_gpio_set_output_high(TFT_BLK_PIN);
    cs_high();
    dc_data();
    scl_low();
    sda_write(0);
}

/* SPI 模式 0：SCK 空闲为低，上升沿采样，MSB 先发 */
static void tft_write_byte(uint8_t data)
{
    for (int i = 7; i >= 0; i--) {
        scl_low();
        sda_write((data >> i) & 0x01);
        __asm__ volatile ("nop");   // 数据建立时间
        scl_high();
        __asm__ volatile ("nop");   // SCK 高电平保持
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

/* 发送一个 RGB565 像素，ST7789 要求高字节在前 */
static inline void tft_write_pixel(uint16_t color)
{
    tft_write_byte((uint8_t)(color >> 8));
    tft_write_byte((uint8_t)(color & 0xFF));
}

/* 连续写入相同像素，调用前需已执行 tft_ramwr_begin() */
static void tft_write_color(uint16_t color, uint32_t count)
{
    uint8_t hi = (uint8_t)(color >> 8);
    uint8_t lo = (uint8_t)(color & 0xFF);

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

void tft_draw_image(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *data)
{
    if (x >= TFT_WIDTH || y >= TFT_HEIGHT || w == 0 || h == 0 || !data)
        return;

    if (x + w > TFT_WIDTH)
        w = TFT_WIDTH - x;
    if (y + h > TFT_HEIGHT)
        h = TFT_HEIGHT - y;

    tft_set_window(x, y, x + w - 1, y + h - 1);
    tft_ramwr_begin();
    for (uint32_t i = 0; i < (uint32_t)w * h; i++)
        tft_write_pixel(data[i]);
    tft_ramwr_end();
}

void tft_blit(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, const uint16_t *data)
{
    if (!data || x0 >= TFT_WIDTH || y0 >= TFT_HEIGHT)
        return;

    if (x1 >= TFT_WIDTH)
        x1 = TFT_WIDTH - 1;
    if (y1 >= TFT_HEIGHT)
        y1 = TFT_HEIGHT - 1;
    if (x0 > x1 || y0 > y1)
        return;

    tft_set_window(x0, y0, x1, y1);
    tft_ramwr_begin();
    uint32_t cnt = (uint32_t)(x1 - x0 + 1) * (y1 - y0 + 1);
    for (uint32_t i = 0; i < cnt; i++)
        tft_write_pixel(data[i]);
    tft_ramwr_end();
}

void tft_draw_4bpp(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                   const uint8_t *data, const uint16_t *pal)
{
    if (x >= TFT_WIDTH || y >= TFT_HEIGHT || w == 0 || h == 0 || !data || !pal)
        return;

    if (x + w > TFT_WIDTH)
        w = TFT_WIDTH - x;
    if (y + h > TFT_HEIGHT)
        h = TFT_HEIGHT - y;

    uint16_t row_bytes = w / 2;   // 4bpp 每字节两个像素，宽度必须为偶数

    tft_set_window(x, y, x + w - 1, y + h - 1);
    tft_ramwr_begin();
    for (uint16_t row = 0; row < h; row++) {
        const uint8_t *p = data + (uint32_t)row * row_bytes;
        for (uint16_t i = 0; i < row_bytes; i++) {
            uint8_t b = p[i];
            tft_write_pixel(pal[b >> 4]);
            tft_write_pixel(pal[b & 0x0F]);
        }
    }
    tft_ramwr_end();
}

void tft_draw_4bpp_rle(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                       const uint8_t *rle, const uint16_t *pal)
{
    if (x >= TFT_WIDTH || y >= TFT_HEIGHT || w == 0 || h == 0 || !rle || !pal)
        return;

    if (x + w > TFT_WIDTH)
        w = TFT_WIDTH - x;
    if (y + h > TFT_HEIGHT)
        h = TFT_HEIGHT - y;

    // 每帧 RLE 数据解码后的字节数，避免异常数据越界写显存
    uint32_t total = (uint32_t)w * h / 2;
    uint32_t done = 0;

    tft_set_window(x, y, x + w - 1, y + h - 1);
    tft_ramwr_begin();
    while (done < total) {
        uint8_t cnt = *rle++;
        uint8_t b = *rle++;
        if (cnt == 0)
            break;
        for (uint8_t k = 0; k < cnt && done < total; k++, done++) {
            tft_write_pixel(pal[b >> 4]);
            tft_write_pixel(pal[b & 0x0F]);
        }
    }
    tft_ramwr_end();
}

void tft_rle_decode(const uint8_t *rle, uint8_t *buf, uint32_t bytes)
{
    uint32_t done = 0;

    if (!rle || !buf)
        return;

    while (done < bytes) {
        uint8_t cnt = *rle++;
        uint8_t b = *rle++;
        if (cnt == 0)
            break;
        for (uint8_t k = 0; k < cnt && done < bytes; k++, done++)
            buf[done] = b;
    }
}

void tft_draw_4bpp_span(uint16_t sx, uint16_t sy, const uint8_t *row,
                        uint16_t x0, uint16_t w, const uint16_t *pal)
{
    if (sx >= TFT_WIDTH || sy >= TFT_HEIGHT || w == 0 || !row || !pal)
        return;

    if (sx + w > TFT_WIDTH)
        w = TFT_WIDTH - sx;

    tft_set_window(sx, sy, sx + w - 1, sy);
    tft_ramwr_begin();
    for (uint16_t i = 0; i < w; i++) {
        uint16_t c = x0 + i;
        uint8_t b = row[c >> 1];
        uint8_t idx = (c & 1) ? (b & 0x0F) : (b >> 4);
        tft_write_pixel(pal[idx]);
    }
    tft_ramwr_end();
}

/* ---------- 5x7 点阵文字 ---------- */

/* 5x7 字形：每字符 7 行，每行低 5 位有效，bit4 是最左边一列 */
static const uint8_t *font_glyph(char c)
{
    static const uint8_t g_w[7] = {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A};
    static const uint8_t g_a[7] = {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F};
    static const uint8_t g_i[7] = {0x04, 0x00, 0x04, 0x04, 0x04, 0x04, 0x04};
    static const uint8_t g_t[7] = {0x00, 0x04, 0x04, 0x0E, 0x04, 0x04, 0x03};
    static const uint8_t g_dot[7] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06};

    switch (c) {
    case 'w': return g_w;
    case 'a': return g_a;
    case 'i': return g_i;
    case 't': return g_t;
    case '.': return g_dot;
    default:  return NULL;
    }
}

void tft_draw_text(const char *s, uint16_t x, uint16_t y, uint8_t scale, uint16_t color)
{
    if (!s || scale == 0)
        return;

    // 只画点亮的像素块，空白处保持调用者已填好的背景色
    for (; *s; s++) {
        const uint8_t *glyph = font_glyph(*s);
        if (glyph) {
            for (uint8_t row = 0; row < 7; row++) {
                for (uint8_t col = 0; col < 5; col++) {
                    if (glyph[row] & (1u << (4 - col))) {
                        tft_fill_rect((uint16_t)(x + col * scale),
                                      (uint16_t)(y + row * scale),
                                      scale, scale, color);
                    }
                }
            }
        }
        x = (uint16_t)(x + 6 * scale);   // 5 列字形 + 1 列间距
    }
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

    // RST 在 tft_gpio_init 里已拉低；先等屏模块供电和内部上电复位稳定 200ms
    rtos_delay_milliseconds(200);

    // 释放硬件复位，等待内部电路稳定后再发初始化命令
    bk_gpio_set_output_high(TFT_RST_PIN);
    rtos_delay_milliseconds(120);

    tft_cmd(0x01);                      // SWRESET
    rtos_delay_milliseconds(120);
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
    rtos_delay_milliseconds(20);

    // 背光保持关闭，由调用者在首帧写入显存后调用 tft_backlight(1) 打开
}

/* 背光开关：on 非 0 点亮，0 熄灭；极性由 TFT_BLK_ON 决定 */
void tft_backlight(uint8_t on)
{
    if ((on != 0) == (TFT_BLK_ON != 0))
        bk_gpio_set_output_high(TFT_BLK_PIN);
    else
        bk_gpio_set_output_low(TFT_BLK_PIN);
}
