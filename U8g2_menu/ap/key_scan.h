#ifndef KEY_SCAN_H
#define KEY_SCAN_H

#include <common/bk_err.h>
#include <driver/gpio.h>

#define KEY_UP_GPIO   GPIO_17
#define KEY_DOWN_GPIO GPIO_16

typedef enum {
    KEY_EVENT_NONE       = 0,
    KEY_EVENT_UP_SHORT   = 1 << 0,
    KEY_EVENT_DOWN_SHORT = 1 << 1,
    KEY_EVENT_UP_LONG    = 1 << 2,
    KEY_EVENT_DOWN_LONG  = 1 << 3,
} key_scan_event_t;

bk_err_t key_scan_init(void);
key_scan_event_t key_scan_poll(void);

#endif
