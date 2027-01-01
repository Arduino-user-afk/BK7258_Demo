/*
 * LVGL 8.3 显示驱动适配层
 *
 * 不调用 SDK 的 lv_vendor_init()（它面向 RGB 硬件显示接口），
 * 而是直接用 lv_disp_drv_t 注册 240x240 的 ST7789 软 SPI 屏幕。
 * 刷新缓冲区为 240x40 像素，整屏分 6 条带下发，每条带约 0.22s。
 */
#include <components/system.h>
#include <os/os.h>
#include <lvgl.h>
#include "tft_lcd.h"
#include "lv_port.h"
#include "shore_cmd.h"
#include "net_time.h"

/* 单缓冲 240x40 像素，占 19.2KB SRAM；行数太小会增加窗口命令开销 */
#define DRAW_BUF_LINES 40

static lv_disp_draw_buf_t s_draw_buf;
static lv_disp_drv_t s_disp_drv;
static lv_color_t s_draw_buf_mem[TFT_WIDTH * DRAW_BUF_LINES];

static void disp_flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    // LVGL 的 RGB565 为本机小端，tft_blit 内部按高字节在前发送给 ST7789
    tft_blit((uint16_t)area->x1, (uint16_t)area->y1,
             (uint16_t)area->x2, (uint16_t)area->y2,
             (const uint16_t *)color_p);
    lv_disp_flush_ready(drv);
}

void lv_port_init(void)
{
    lv_init();

    lv_disp_draw_buf_init(&s_draw_buf, s_draw_buf_mem, NULL,
                          TFT_WIDTH * DRAW_BUF_LINES);

    lv_disp_drv_init(&s_disp_drv);
    s_disp_drv.hor_res = TFT_WIDTH;
    s_disp_drv.ver_res = TFT_HEIGHT;
    s_disp_drv.flush_cb = disp_flush;
    s_disp_drv.draw_buf = &s_draw_buf;
    lv_disp_drv_register(&s_disp_drv);
}

void lv_port_run(void)
{
    while (1) {
        // 在 LVGL 任务上下文应用串口命令提交的配置修改
        shore_cmd_poll();
        // 把 RTC 时间同步到界面（NTP 校准或用户手动设置后生效）
        net_time_tick();
        // lv_conf.h 已开启 LV_TICK_CUSTOM，直接取系统毫秒时间
        uint32_t idle = lv_timer_handler();
        if (idle < 5)
            idle = 5;
        if (idle > 10)
            idle = 10;
        rtos_delay_milliseconds(idle);
    }
}
