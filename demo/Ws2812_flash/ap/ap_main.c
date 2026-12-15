#include "bk_private/bk_init.h"
#include <components/log.h>
#include <os/os.h>

#include "bsp_gpio.h"
#include "uart.h"
#include "ws2812.h"

#define TAG "led_flash"

/*
 * BK7258 应用入口：初始化 SDK、板级供电和 WS2812 驱动，设置启动亮度，
 * 再启动独立的串口命令模块。灯效由串口命令触发，主任务保持休眠。
 */
int main(void)
{
    bk_err_t ret = bk_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "系统初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = bsp_gpio_init_power_master();
    if (ret != BK_OK) {
        BK_LOGW(TAG, "板级供电初始化失败，错误码=%d\r\n", ret);
    }

    /* 应用层设置初始亮度；32 表示输入颜色最大值 255 被缩放为 32。 */
    ret = WS2812B_SetBrightness(32);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "亮度设置失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = WS2812B_Init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "WS2812 初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = uart_cli_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "串口命令模块初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    BK_LOGI(TAG, "初始化完成；从 CP 串口输入 ap_cmd led_flash help 查看命令\r\n");
    while (1) {
        rtos_delay_milliseconds(1000);
    }
}
