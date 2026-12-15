#ifndef KEY_SCAN_H
#define KEY_SCAN_H

#include <common/bk_err.h>

/* 事件值设计为独立位，key_scan_poll() 可以用按位或合并多个事件。 */
typedef enum {
    KEY_EVENT_NONE       = 0,      /* 没有新的按键操作。 */
    KEY_EVENT_UP_SHORT   = 1 << 0, /* 上键短按：选中项向前移动。 */
    KEY_EVENT_DOWN_SHORT = 1 << 1, /* 下键短按：选中项向后移动。 */
    KEY_EVENT_UP_LONG    = 1 << 2, /* 上键长按：返回上一级。 */
    KEY_EVENT_DOWN_LONG  = 1 << 3, /* 下键长按：进入子菜单/详情。 */
} key_scan_event_t;

/* 初始化按键扫描状态；GPIO 必须先由 menu_draw_init() 配置。 */
bk_err_t key_scan_init(void);

/* 轮询按键状态并返回本次产生的事件位掩码。 */
key_scan_event_t key_scan_poll(void);

#endif
