#include "bk_private/bk_init.h"
#include <components/log.h>
#include <os/os.h>

#include "Timer_handle.h"
#include "ws2812.h"

#define TAG "timer_ws2812"
#define WS2812_BRIGHTNESS 32

int main(void)
{
    bk_err_t ret = bk_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "系统初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    /* 限制灯带亮度，避免 12 颗灯以满亮度同时点亮时电流过大。 */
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

    /* 上电先显示绿色，再启动定时器；第一次中断后切换为熄灭。 */
    ret = Color_LED(0, 255, 0);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "绿色灯带帧发送失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = Timer_handle_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "定时器初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    BK_LOGI(TAG, "定时器已启动：绿色灯带每 500 ms 切换亮灭\r\n");

    while (1) {
        ret = Timer_handle_wait_and_update_led();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "定时器事件处理或灯带更新失败，错误码=%d\r\n", ret);
            rtos_delay_milliseconds(10);
        }
    }
}
