#include "bk_private/bk_init.h"
#include <components/log.h>
#include <os/os.h>

#include "key_scan.h"
#include "menu_draw.h"

#define TAG "u8g2_menu"
#define KEY_SCAN_INTERVAL_MS 10

int main(void)
{
    bk_err_t ret = bk_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "System init failed: %d\r\n", ret);
        return -1;
    }

    ret = menu_draw_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "OLED/menu init failed: %d\r\n", ret);
        return -1;
    }

    ret = key_scan_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "Key init failed: %d\r\n", ret);
        return -1;
    }

    while (1) {
        key_scan_event_t event = key_scan_poll();
        if (event != KEY_EVENT_NONE) {
            ret = menu_draw_handle_key_event(event);
            if (ret != BK_OK) {
                BK_LOGE(TAG, "Menu update failed: %d\r\n", ret);
            }
        }
        rtos_delay_milliseconds(KEY_SCAN_INTERVAL_MS);
    }
}
