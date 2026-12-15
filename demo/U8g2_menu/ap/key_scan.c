#include "key_scan.h"
#include <driver/gpio.h>
#include <components/log.h>
#include <os/os.h>

#define TAG "menu_keys"

/* 保存单颗按键的去抖状态及其短按/长按事件映射。 */
typedef struct {
    gpio_id_t pin;                    /* 按键连接的 BK7258 GPIO。 */
    key_scan_event_t short_event;     /* 未达到长按阈值时，松开后上报的事件。 */
    key_scan_event_t long_event;      /* 持续按下达到阈值时上报的事件。 */
    uint8_t state;                    /* 已确认的按下/松开状态，按下为 1。 */
    uint8_t last_state;               /* 最近一次采样状态，稳定 20 ms 后才确认。 */
    uint8_t long_sent;                /* 当前这次按压是否已上报长按。 */
    uint32_t time;                    /* last_state 上一次变化的时间，用于消抖。 */
    uint32_t last_time;               /* 确认按下的时间，用于计算长按时长。 */
} key_state_t;

/* 按键低电平有效：GPIO17 是上键，GPIO16 是下键。 */
static key_state_t s_keys[] = {
    {GPIO_17, KEY_EVENT_UP_SHORT, KEY_EVENT_UP_LONG, 0, 0, 0, 0, 0},
    {GPIO_16, KEY_EVENT_DOWN_SHORT, KEY_EVENT_DOWN_LONG, 0, 0, 0, 0, 0},
};

/*
 * 在 menu_draw_init() 配好 GPIO 后调用。读取初始电平并初始化计时，
 * 避免启动时把按键当前状态误判成一次新按键事件。
 */
bk_err_t key_scan_init(void)
{
    for (uint32_t i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++) {
        uint8_t pressed = bk_gpio_get_input(s_keys[i].pin) == 0;
        s_keys[i].state = pressed;
        s_keys[i].last_state = pressed;
        s_keys[i].long_sent = 0;
        s_keys[i].time = rtos_get_time();
        s_keys[i].last_time = s_keys[i].time;
    }

    BK_LOGI(TAG, "Keys ready: GPIO17=UP, GPIO16=DOWN\r\n");
    return BK_OK;
}

/*
 * 更新一颗按键的去抖状态并产生至多一个事件：
 * 短按在确认松开时产生，长按在达到阈值时产生且本次按压只产生一次。
 */
static key_scan_event_t key_update_state(key_state_t *key, uint32_t now)
{
    /* 按键按下接地，因此 GPIO 读到低电平表示按下。 */
    uint8_t pressed = bk_gpio_get_input(key->pin) == 0;

    if (pressed != key->last_state) {
        key->last_state = pressed;
        key->time = now;
    }

    if (key->last_state != key->state &&
        (uint32_t)(now - key->time) >= 20) {
        key->state = key->last_state;
        if (key->state) {
            key->last_time = now;
            key->long_sent = 0;
        } else if (!key->long_sent) {
            /* 未达到长按时间的按压，在松开时作为短按上报。 */
            return key->short_event;
        }
    }

    if (key->state && !key->long_sent &&
        (uint32_t)(now - key->last_time) >= 700) {
        key->long_sent = 1;
        return key->long_event;
    }

    return KEY_EVENT_NONE;
}

/*
 * 扫描全部按键并合并事件位。主循环每 10 ms 调用一次，
 * 返回值可通过 KEY_EVENT_* 位掩码检查同时发生的事件。
 */
key_scan_event_t key_scan_poll(void)
{
    uint32_t now = rtos_get_time();
    key_scan_event_t events = KEY_EVENT_NONE;

    for (uint32_t i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++) {
        events = (key_scan_event_t)(events | key_update_state(&s_keys[i], now));
    }

    return events;
}
