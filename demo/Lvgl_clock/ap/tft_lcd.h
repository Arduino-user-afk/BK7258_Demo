#pragma once

#include <stdint.h>
#include <driver/gpio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 240x240 ST7789 屏幕参数 */
#define TFT_WIDTH       240
#define TFT_HEIGHT      240

/*
 * 接线定义（按用户实际接线）：
 *   SCL -> GPIO0, SDA(MOSI) -> GPIO1, CS -> GPIO20,
 *   DC -> GPIO41, RST -> GPIO40, BLK -> GPIO19
 * 注意：BK7258 的 GPIO0/GPIO1 没有硬件 SPI 复用功能，本驱动使用软件 SPI；
 * 若改接到 GPIO2(SCK)/GPIO4(MOSI)/GPIO3(CS) 可换成硬件 SPI 提高刷屏速度。
 */
#define TFT_SCK_PIN     GPIO_0
#define TFT_MOSI_PIN    GPIO_1
#define TFT_CS_PIN      GPIO_20
#define TFT_DC_PIN      GPIO_41
#define TFT_RST_PIN     GPIO_40
#define TFT_BLK_PIN     GPIO_19

/* 背光有效电平，模块为高电平点亮时填 1 */
#define TFT_BLK_ON      1

/* 方向设置：0x00 竖屏正向；其他常用值 0x60 横屏、0xC0 倒屏、0xA0 横屏反向 */
#define TFT_MADCTL      0x00

/* 是否开启反色，多数 IPS ST7789 模块需要开启；若颜色相反改成 0 */
#define TFT_INVERT      1

void tft_init(void);
void tft_backlight(uint8_t on);
void tft_fill_screen(uint16_t color);
void tft_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void tft_draw_pixel(uint16_t x, uint16_t y, uint16_t color);
void tft_draw_color_bars(void);

/* 绘制 RGB565 位图，data 为逐像素原生 RGB565 值（高字节在前发送） */
void tft_draw_image(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *data);

/*
 * LVGL flush 专用接口：把 x0..x1、y0..y1（含端点）区域的 RGB565 像素
 * 按行优先顺序发送到 ST7789 显存，像素值同样按高字节在前发送。
 */
void tft_blit(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, const uint16_t *data);

/* 绘制 4bpp 索引位图：每字节两个像素（高 4 位在左），颜色查 16 色调色板 */
void tft_draw_4bpp(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                   const uint8_t *data, const uint16_t *pal);

/* 绘制 RLE 压缩的 4bpp 索引位图：每段 [count][byte]，count 1..255 */
void tft_draw_4bpp_rle(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                       const uint8_t *rle, const uint16_t *pal);

/* 把 RLE 压缩的 4bpp 数据解码到 RAM 缓冲，bytes 为解码后字节数 */
void tft_rle_decode(const uint8_t *rle, uint8_t *buf, uint32_t bytes);

/* 从 4bpp 帧缓冲绘制一行中的一段：row 指向该行首字节，x0 为行内起始像素，w 为像素数 */
void tft_draw_4bpp_span(uint16_t sx, uint16_t sy, const uint8_t *row,
                        uint16_t x0, uint16_t w, const uint16_t *pal);

/* 绘制 5x7 点阵字符串（支持 wait. 和空格），每个点放大 scale 倍，仅画前景色像素 */
void tft_draw_text(const char *s, uint16_t x, uint16_t y, uint8_t scale, uint16_t color);

#ifdef __cplusplus
}
#endif
