#ifndef TIMER_HANDLE_H
#define TIMER_HANDLE_H

#include <common/bk_err.h>

/* 初始化周期定时器；首次调用时应先初始化 WS2812 并点亮绿色。 */
bk_err_t Timer_handle_init(void);

/* 等待下一个定时器事件，并在任务上下文更新灯带亮灭状态。 */
bk_err_t Timer_handle_wait_and_update_led(void);

#endif