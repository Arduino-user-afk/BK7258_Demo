#include "key_scan.h"

#include <components/log.h>
#include <os/os.h>

#define TAG "menu_keys"
#define KEY_DEBOUNCE_MS   20
#define KEY_LONG_PRESS_MS 700

typedef struct {
    gpio_id_t pin;
    key_scan_event_t short_event;
    key_scan_event_t long_event;
    /* candidate_pressed 用于去抖；stable_pressed 是确认后的按键状态。 */
    uint8_t candidate_pressed;
    uint8_t stable_pressed;
    uint8_t long_event_sent;
    uint32_t candidate_since;
    uint32_t pressed_since;
} key_state_t;

static key_state_t s_keys[] = {
    {KEY_UP_GPIO, KEY_EVENT_UP_SHORT, KEY_EVENT_UP_LONG, 0, 0, 0, 0, 0},
    {KEY_DOWN_GPIO, KEY_EVENT_DOWN_SHORT, KEY_EVENT_DOWN_LONG, 0, 0, 0, 0, 0},
};

bk_err_t key_scan_init(void)
{
    for (uint32_t i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++) {
        uint8_t pressed = bk_gpio_get_input(s_keys[i].pin) == 0;
        s_keys[i].candidate_pressed = pressed;
        s_keys[i].stable_pressed = pressed;
        s_keys[i].long_event_sent = 0;
        s_keys[i].candidate_since = rtos_get_time();
        s_keys[i].pressed_since = s_keys[i].candidate_since;
    }

    BK_LOGI(TAG, "Keys ready: GPIO17=UP, GPIO16=DOWN\r\n");
    return BK_OK;
}

static key_scan_event_t key_update_state(key_state_t *key, uint32_t now)
{
    /* 按键按下接地，因此 GPIO 读到低电平表示按下。 */
    uint8_t pressed = bk_gpio_get_input(key->pin) == 0;

    if (pressed != key->candidate_pressed) {
        key->candidate_pressed = pressed;
        key->candidate_since = now;
    }

    if (key->candidate_pressed != key->stable_pressed &&
        (uint32_t)(now - key->candidate_since) >= KEY_DEBOUNCE_MS) {
        key->stable_pressed = key->candidate_pressed;
        if (key->stable_pressed) {
            key->pressed_since = now;
            key->long_event_sent = 0;
        } else if (!key->long_event_sent) {
            /* 未达到长按时间的按压，在松开时作为短按上报。 */
            return key->short_event;
        }
    }

    if (key->stable_pressed && !key->long_event_sent &&
        (uint32_t)(now - key->pressed_since) >= KEY_LONG_PRESS_MS) {
        key->long_event_sent = 1;
        return key->long_event;
    }

    return KEY_EVENT_NONE;
}

key_scan_event_t key_scan_poll(void)
{
    uint32_t now = rtos_get_time();
    key_scan_event_t events = KEY_EVENT_NONE;

    for (uint32_t i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++) {
        events = (key_scan_event_t)(events | key_update_state(&s_keys[i], now));
    }

    return events;
}
