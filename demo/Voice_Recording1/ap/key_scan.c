/*
 * 单按键 P17 非阻塞消抖扫描。
 *
 * 按键 P17 内部上拉，按下为低电平（0），松开为高电平（1）。
 * 原始电平 raw 连续保持 20ms 不变才更新稳定电平 stable，
 * 只在 stable 由 1 变为 0 时输出一次 KEY_EVENT_P17。
 */
#include "key_scan.h"

#include <driver/gpio.h>
#include <os/os.h>
#include <components/log.h>

#include "gpio_driver.h"

#define TAG             "KEY"
#define KEY_PIN         GPIO_17
#define KEY_DEBOUNCE_MS 20   // 消抖时间 20ms

static uint8_t s_raw = 1;       // 最近一次读到的原始电平，1=松开，0=按下
static uint8_t s_stable = 1;    // 消抖确认后的稳定电平
static uint32_t s_raw_time;     // raw 最近变化的时间戳，单位 ms

bk_err_t key_scan_init(void)
{
    const gpio_config_t cfg = {
        .io_mode = GPIO_INPUT_ENABLE,
        .pull_mode = GPIO_PULL_UP_EN,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };
    bk_err_t ret;

    ret = bk_gpio_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "gpio driver init failed, ret=%d\r\n", ret);
        return ret;
    }

    // P17 默认复用为 LCD_HSYNC，先解除复用再改成普通上拉输入
    ret = gpio_dev_unmap(KEY_PIN);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "unmap P17 failed, ret=%d\r\n", ret);
        return ret;
    }

    ret = bk_gpio_set_config(KEY_PIN, &cfg);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "config P17 failed, ret=%d\r\n", ret);
        return ret;
    }

    // 记录上电初始电平，避免开机时按键已按下被误判为一次事件
    s_raw = bk_gpio_get_input(KEY_PIN) ? 1 : 0;
    s_stable = s_raw;
    s_raw_time = rtos_get_time();
    return BK_OK;
}

uint8_t key_scan(void)
{
    uint32_t now = rtos_get_time();
    uint8_t raw = bk_gpio_get_input(KEY_PIN) ? 1 : 0;

    if (raw != s_raw) {
        s_raw = raw;
        s_raw_time = now;
        return 0;
    }

    if (s_stable != s_raw && (uint32_t)(now - s_raw_time) >= KEY_DEBOUNCE_MS) {
        s_stable = s_raw;
        if (s_stable == 0)
            return KEY_EVENT_P17;
    }

    return 0;
}
