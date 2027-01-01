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

/*
 * 视频流连续写入接口（PC 端按 RGB565 大端字节流发送）：
 *   tft_video_start(w, h) 设置 (0,0,w,h) 窗口并进入连续写像素状态；
 *   tft_video_write(data, len) 可多次调用，逐字节写入显存；
 *   tft_video_end() 结束一帧。
 */
void tft_video_start(uint16_t w, uint16_t h);
void tft_video_write(const uint8_t *data, uint32_t len);
void tft_video_end(void);

#ifdef __cplusplus
}
#endif
