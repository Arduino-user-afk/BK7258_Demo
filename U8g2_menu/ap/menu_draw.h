#ifndef MENU_DRAW_H
#define MENU_DRAW_H

#include <common/bk_err.h>

#include "key_scan.h"

// 配置按键 GPIO、初始化 OLED/U8g2 并绘制根菜单
bk_err_t menu_draw_init(void);

//根据 key_scan_event_t 更新菜单状态；显示传输失败时返回错误码
bk_err_t menu_draw_handle_key_event(key_scan_event_t event);

#endif
