#include "bk_private/bk_init.h"
#include <components/log.h>
#include <os/os.h>

#include "key_scan.h"
#include "ws2812.h"

#define TAG "button_ws2812"
#define WS2812_BRIGHTNESS 32
#define KEY_SCAN_INTERVAL_MS 10

int main(void)
{
    bk_err_t ret = bk_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "系统初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = WS2812B_SetBrightness(WS2812_BRIGHTNESS);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "亮度设置失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = WS2812B_Init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "WS2812 初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = key_scan_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "按键 GPIO 初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    while (1) {
        ret = key_scan();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "按键颜色更新失败，错误码=%d\r\n", ret);
        }
        rtos_delay_milliseconds(KEY_SCAN_INTERVAL_MS);
    }
}
