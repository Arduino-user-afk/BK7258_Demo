#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化 LVGL 8.3 与 240x240 ST7789 显示驱动 */
void lv_port_init(void);

/* 主循环：持续处理 LVGL 定时器与刷新（不返回） */
void lv_port_run(void);

#ifdef __cplusplus
}
#endif
