/*
 * Edge Impulse SDK 在 BK7258/Armino 上的移植层。
 * 提供内存、计时、延时、日志和 TFLite Micro DebugLog 所需接口。
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "edge-impulse-sdk/porting/ei_classifier_porting.h"
#include "edge-impulse-sdk/tensorflow/lite/micro/debug_log.h"

#include <components/log.h>
#include <os/mem.h>
#include <os/os.h>

#define TAG "EI"

/* 推理过程支持被其他任务打断取消，这里不做取消，直接返回 OK */
EI_IMPULSE_ERROR ei_run_impulse_check_canceled(void)
{
    return EI_IMPULSE_OK;
}

/* 当前平台不需要切换串口波特率 */
void ei_serial_set_baudrate(int baudrate)
{
    (void)baudrate;
}

/*
 * 延时接口。
 * time_ms：毫秒，<=0 时不等待。
 * 返回 EI_IMPULSE_OK。
 */
EI_IMPULSE_ERROR ei_sleep(int32_t time_ms)
{
    if (time_ms > 0)
        rtos_delay_milliseconds((uint32_t)time_ms);

    return EI_IMPULSE_OK;
}

/* 返回系统运行毫秒数，tick 为 1000Hz */
uint64_t ei_read_timer_ms(void)
{
    return (uint64_t)rtos_get_time();
}

/* 返回系统运行微秒数，由毫秒换算 */
uint64_t ei_read_timer_us(void)
{
    return (uint64_t)rtos_get_time() * 1000ULL;
}

/* SDK 内部单字符输出未使用，统一走 ei_printf */
void ei_putchar(char c)
{
    (void)c;
}

/* SDK 内部单字符输入未使用 */
char ei_getchar(void)
{
    return 0;
}

/*
 * SDK 日志输出，转发到 Armino 日志系统。
 * format：printf 风格格式串；其余参数为可变参数。
 */
void ei_printf(const char *format, ...)
{
    char buf[160];
    va_list args;

    va_start(args, format);
    vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);

    BK_LOGI(TAG, "%s", buf);
}

/*
 * 浮点输出：串口 printf 不支持 %f，改用整数拆出 3 位小数打印。
 * f：要打印的浮点数。
 */
void ei_printf_float(float f)
{
    int32_t n = (int32_t)(f * 1000.0f);

    if (n < 0) {
        ei_printf("-");
        n = -n;
    }
    ei_printf("%d.%03d", (int)(n / 1000), (int)(n % 1000));
}

/* 分配 size 字节内存，返回指针，失败返回 NULL */
void *ei_malloc(size_t size)
{
    return os_malloc(size);
}

/*
 * 分配并清零 nitems * size 字节内存。
 * 返回指针，失败返回 NULL。
 */
void *ei_calloc(size_t nitems, size_t size)
{
    if (nitems == 0 || size == 0)
        return NULL;

    return os_zalloc(nitems * size);
}

/* 释放 ei_malloc/ei_calloc 分配的内存，ptr 为 NULL 时忽略 */
void ei_free(void *ptr)
{
    if (ptr)
        os_free(ptr);
}

/* TFLite Micro 内部日志输出，转发到串口 */
void DebugLog(const char *s)
{
    BK_LOGI("TFL", "%s", s);
}
