#ifndef __KEY_SCAN_H__
#define __KEY_SCAN_H__

#include <stdint.h>
#include <common/bk_include.h>

/*
 * 三按键非阻塞扫描模块
 *
 * 硬件接线：
 *   P17 / GPIO17 -> 上一首
 *   P16 / GPIO16 -> 下一首
 *   P14 / GPIO14 -> 暂停 / 继续
 * 三个按键均使用内部上拉，按下时读到低电平。
 *
 * 使用方式：
 *   1. 上电调用 key_scan_init() 配置 GPIO。
 *   2. 主循环每约 10ms 调用一次 key_scan()，返回本次新产生的按键事件。
 *   3. key_scan() 内部只读 GPIO 和比较时间戳，不阻塞，不影响音频播放。
 */

// 按键事件位掩码，可同时返回多个按键事件
typedef enum {
    KEY_EVENT_PREV = 1 << 0,    // P17 上一首
    KEY_EVENT_NEXT = 1 << 1,    // P16 下一首
    KEY_EVENT_PLAY = 1 << 2,    // P14 暂停/继续
} key_event_t;

/*
 * 配置 P14/P16/P17 为普通 GPIO 上拉输入。
 * 返回 BK_OK 表示成功；失败返回对应 GPIO 错误码。
 * 副作用：会取消 P14/P16/P17 默认的 LCD 复用配置。
 */
bk_err_t key_scan_init(void);

/*
 * 非阻塞扫描一次按键状态。
 * 返回本次新产生的按键事件位组合（KEY_EVENT_xxx），无事件返回 0。
 * 每按一次只产生一次按下沿事件，松开不会产生事件，无需在主循环里等待松开。
 */
uint8_t key_scan(void);

#endif
