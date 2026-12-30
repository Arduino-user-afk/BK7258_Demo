//BK7258 蓝牙音箱工程测试
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>

#include "bluetooth_player.h"
#include "reset_reason.h"

#define TAG "bt_player"

/*
 * 应用主入口。
 * 返回值：0（正常情况下不会返回，蓝牙任务在初始化后持续运行）。
 * 副作用：初始化系统与蓝牙音箱，失败时打印错误日志。
 */
int main(void)
{
    bk_init();

    BK_LOGI(TAG, "BK7258 bluetooth speaker start, reset reason=0x%x\n",
            (unsigned int)reset_reason_init());

    if (bluetooth_player_init() != 0)
        BK_LOGE(TAG, "bluetooth player init failed\n");

    return 0;
}
