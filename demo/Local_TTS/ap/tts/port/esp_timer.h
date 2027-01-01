/*
 * ESP-IDF esp_timer 兼容层（BK7258 移植用）。
 * 引擎只用 esp_timer_get_time() 做耗时统计和阶段计时，精度要求不高，
 * 这里用 FreeRTOS 毫秒 tick 换算成微秒。
 */
#pragma once

#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include <os/os.h>
#ifdef __cplusplus
}
#endif

static inline int64_t esp_timer_get_time(void)
{
    return (int64_t)rtos_get_time() * 1000;
}
