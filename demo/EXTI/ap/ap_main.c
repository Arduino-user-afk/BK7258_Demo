#include "bk_private/bk_init.h"
#include <components/log.h>
#include <os/os.h>

#include "key_scan.h"

#define TAG "Practical PI"

int main(void)
{
    bk_err_t ret = bk_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "系统初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = key_scan_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "按键外部中断初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    BK_LOGI(TAG, "READY: EXTI falling-edge key test\r\n");

    while (1) {
        ret = key_wait_for_interrupt();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "等待按键中断失败，错误码=%d\r\n", ret);
            rtos_delay_milliseconds(10);
            continue;
        }

        ret = key_handle_interrupt();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "按键中断事件处理失败，错误码=%d\r\n", ret);
        }
    }
}
