#ifndef KEY_SCAN_H
#define KEY_SCAN_H

#include <stdint.h>
#include <common/bk_err.h>

/*
 * 单按键 P17 非阻塞扫描模块。
 *
 * 硬件：P17 内部上拉输入，按键另一端接 GND，按下读到低电平。
 * 使用：上电调用 key_scan_init()，主循环每 5~10ms 调用一次 key_scan()；
 *       只在消抖确认的按下沿返回一次 KEY_EVENT_P17，松开和长按不重复触发。
 */

#define KEY_EVENT_P17   (1 << 0)    // P17 新按下事件

/*
 * 配置 P17 为上拉输入。
 * 返回 BK_OK 成功，其他值为 GPIO 初始化错误码；
 * 副作用：取消 P17 默认的 LCD_HSYNC 第二功能复用。
 */
bk_err_t key_scan_init(void);

/*
 * 非阻塞扫描一次 P17。
 * 返回 KEY_EVENT_P17 表示本次确认了一次新的按下，0 表示没有事件。
 */
uint8_t key_scan(void);

#endif
