/*
 * BK7258 视频播放 / 电脑副屏接收端
 *
 * 数据链路：PC ffmpeg 解码 -> Python 缩放转 RGB565 -> UART2 分包发送
 *           -> MCU 接收并连续写入 ST7789 显存
 *
 * 协议（PC -> MCU）：
 *   帧头 10 字节：AA 55 01 w_lo w_hi h_lo h_hi format(0=RGB565大端) frame_id chk
 *                 chk = 从 cmd 到 frame_id 的逐字节异或
 *   像素数据：w*h*2 字节 RGB565 大端，按 1024 字节分块发送
 *   MCU 应答：'R' 收到帧头准备接收；'A' 收到一块（随后刷屏）；'E' 出错/超时
 */

#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>

#include "tft_lcd.h"
#include "video_uart.h"

#define TAG "TFT_LCD_Video"

#define VIDEO_SYNC0         0xAA
#define VIDEO_SYNC1         0x55
#define VIDEO_CMD_FRAME     0x01
#define VIDEO_FMT_RGB565    0x00

#define VIDEO_ACK_READY     'R'
#define VIDEO_ACK_CHUNK     'A'
#define VIDEO_NACK          'E'

#define VIDEO_CHUNK_SIZE    1024        /* 每块字节数，偶数保证像素不被拆开 */
#define VIDEO_RX_TIMEOUT_MS 1000        /* 单块接收超时 1s */

static uint8_t s_chunk[VIDEO_CHUNK_SIZE];

/* 等待 AA 55 同步头；若 0xAA 后又收到 0xAA 则继续把它当作同步头起始 */
static void video_wait_sync(void)
{
    uint8_t b;
    int state = 0;

    while (state < 2) {
        video_uart_read_block(&b, 1);
        if (state == 0) {
            if (b == VIDEO_SYNC0)
                state = 1;
        } else {
            if (b == VIDEO_SYNC1)
                state = 2;
            else if (b != VIDEO_SYNC0)
                state = 0;
        }
    }
}

/* 解析帧头剩余 8 字节，成功返回 1，并把宽高和帧号带出 */
static int video_read_header(uint16_t *w, uint16_t *h, uint8_t *fid)
{
    uint8_t hdr[8];
    uint8_t chk = 0;

    video_uart_read_block(hdr, sizeof(hdr));

    for (int i = 0; i < 7; i++)
        chk ^= hdr[i];
    if (chk != hdr[7])
        return 0;
    if (hdr[0] != VIDEO_CMD_FRAME || hdr[5] != VIDEO_FMT_RGB565)
        return 0;

    uint16_t ww = (uint16_t)(hdr[1] | (hdr[2] << 8));
    uint16_t hh = (uint16_t)(hdr[3] | (hdr[4] << 8));
    if (ww == 0 || hh == 0 || ww > TFT_WIDTH || hh > TFT_HEIGHT)
        return 0;

    *w = ww;
    *h = hh;
    *fid = hdr[6];
    return 1;
}

int main(void)
{
    bk_init();
    BK_LOGI(TAG, "READY: ST7789 240x240 video stream\r\n");

    tft_init();
    tft_fill_screen(0x0000);
    tft_backlight(1);

    video_uart_init();
    BK_LOGI(TAG, "video UART%d(GPIO%d RX/GPIO%d TX) %d bps ready\r\n",
            VIDEO_UART_ID, VIDEO_UART_RX_PIN, VIDEO_UART_TX_PIN, VIDEO_UART_BAUD);

    uint32_t frames = 0;
    uint32_t t0 = rtos_get_time();
    uint16_t last_w = 0, last_h = 0;

    while (1) {
        uint16_t w, h;
        uint8_t fid;

        video_wait_sync();
        if (!video_read_header(&w, &h, &fid)) {
            video_uart_send_byte(VIDEO_NACK);
            continue;
        }

        // 分辨率变化时清一次黑屏，避免旧画面残留在居中窗口外
        if (w != last_w || h != last_h) {
            tft_fill_screen(0x0000);
            last_w = w;
            last_h = h;
        }

        video_uart_send_byte(VIDEO_ACK_READY);
        tft_video_start(w, h);

        uint32_t total = (uint32_t)w * h * 2;
        uint32_t done = 0;
        int ok = 1;

        while (done < total) {
            uint32_t chunk = total - done;
            if (chunk > VIDEO_CHUNK_SIZE)
                chunk = VIDEO_CHUNK_SIZE;

            if (video_uart_read_timeout(s_chunk, chunk, VIDEO_RX_TIMEOUT_MS) != (int)chunk) {
                ok = 0;
                break;
            }

            // 先应答再刷屏：PC 发下一块进 kfifo 的同时 MCU 刷当前块，收发与刷屏流水并行
            video_uart_send_byte(VIDEO_ACK_CHUNK);
            tft_video_write(s_chunk, chunk);
            done += chunk;
        }

        tft_video_end();

        if (!ok) {
            video_uart_send_byte(VIDEO_NACK);
            continue;
        }

        frames++;
        if ((frames % 5) == 0) {
            uint32_t elapsed = rtos_get_time() - t0;
            BK_LOGI(TAG, "frames %lu, %lu ms/frame, fid %u\r\n",
                    (unsigned long)frames, (unsigned long)(elapsed / 5), fid);
            t0 = rtos_get_time();
        }
    }

    return 0;
}
