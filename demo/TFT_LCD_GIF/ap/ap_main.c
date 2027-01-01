#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>

#include "tft_lcd.h"
#include "image_data.h"

#define TAG "TFT_LCD_GIF"

#define GIF_ROW_BYTES  (GIF_W / 2)              /* 4bpp 每行字节数 */
#define GIF_BUF_BYTES  (GIF_W * GIF_H / 2)      /* 一帧解码后字节数 */

/* 上一帧和当前帧的 4bpp 缓冲，用于逐字节比较找出变化区域 */
static uint8_t gif_buf_a[GIF_BUF_BYTES];
static uint8_t gif_buf_b[GIF_BUF_BYTES];

/*
 * 只重绘相邻两帧中发生变化的像素段。
 * 每行按字节比较（1 字节 = 2 像素），连续变化字节合成一段；
 * 中间只隔 1 个未变化字节（2 像素）也合并进来，减少窗口命令次数。
 */
static void gif_draw_delta(const uint8_t *prev, const uint8_t *cur)
{
    const uint16_t gx = (TFT_WIDTH - GIF_W) / 2;
    const uint16_t gy = (TFT_HEIGHT - GIF_H) / 2;

    for (uint16_t row = 0; row < GIF_H; row++) {
        const uint8_t *pa = prev + row * GIF_ROW_BYTES;
        const uint8_t *pb = cur + row * GIF_ROW_BYTES;
        uint16_t c = 0;

        while (c < GIF_ROW_BYTES) {
            // 跳过未变化的字节
            while (c < GIF_ROW_BYTES && pa[c] == pb[c])
                c++;
            if (c >= GIF_ROW_BYTES)
                break;

            uint16_t start = c;
            uint16_t end = c;

            while (c < GIF_ROW_BYTES) {
                if (pa[c] != pb[c]) {
                    c++;
                    end = c;
                } else if (c + 1 < GIF_ROW_BYTES && pa[c + 1] != pb[c + 1]) {
                    c++;    // 允许 1 字节间隙，下一轮会把它并入段内
                } else {
                    break;
                }
            }

            tft_draw_4bpp_span((uint16_t)(gx + start * 2), (uint16_t)(gy + row),
                               pb, (uint16_t)(start * 2), (uint16_t)((end - start) * 2),
                               gif_palette);
        }
    }
}

/* 播放完整 GIF：首帧整帧绘制，后续帧只发送变化像素段 */
static void gif_play(void)
{
    const uint16_t gx = (TFT_WIDTH - GIF_W) / 2;
    const uint16_t gy = (TFT_HEIGHT - GIF_H) / 2;
    uint8_t *prev = gif_buf_a;
    uint8_t *cur = gif_buf_b;

    tft_rle_decode(gif_data + gif_offsets[0], prev, GIF_BUF_BYTES);
    tft_draw_4bpp(gx, gy, GIF_W, GIF_H, prev, gif_palette);

    for (int i = 1; i < GIF_FRAMES; i++) {
        tft_rle_decode(gif_data + gif_offsets[i], cur, GIF_BUF_BYTES);
        gif_draw_delta(prev, cur);

        uint8_t *tmp = prev;
        prev = cur;
        cur = tmp;
    }
}

int main(void)
{
    bk_init();
    BK_LOGI(TAG, "READY: ST7789 240x240 GIF demo\r\n");

    tft_init();
    // 先把静态图片写进显存再开背光，避免看到未初始化的灰屏
    tft_draw_image(0, 0, IMG_W, IMG_H, static_img);
    tft_backlight(1);
    BK_LOGI(TAG, "static image shown\r\n");

    while (1) {
        // 1. 静态表情图片停留 3s
        rtos_delay_milliseconds(3000);

        // 2. 白色背景黑色文字 wait...，停留 1s
        tft_fill_screen(0xFFFF);
        tft_draw_text("wait...", (TFT_WIDTH - 164) / 2, (TFT_HEIGHT - 28) / 2, 4, 0x0000);
        rtos_delay_milliseconds(1000);

        // 清掉 wait... 文字区域，避免 GIF 只覆盖中间小块时文字残留在屏幕上
        tft_fill_rect((TFT_WIDTH - 164) / 2, (TFT_HEIGHT - 28) / 2, 164, 28, 0xFFFF);

        // 3. 逐帧播放 GIF 动画（变化像素增量重绘，平均约 140ms/帧）
        uint32_t t0 = rtos_get_time();
        gif_play();
        BK_LOGI(TAG, "gif done in %lu ms\r\n", (unsigned long)(rtos_get_time() - t0));

        // 4. 回到开头，重新显示静态图片
        tft_draw_image(0, 0, IMG_W, IMG_H, static_img);
    }
    return 0;
}
