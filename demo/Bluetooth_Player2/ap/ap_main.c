// BK7258 蓝牙音箱工程（ES8311 + NS4150B）
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>

#include "bluetooth_player.h"

#define TAG "bt_player"

/*
 * 应用主入口。
 * 职责：初始化系统并启动经典蓝牙 A2DP Sink 音箱功能。
 * 副作用：bt_manager/a2dp_sink 初始化后由常驻任务持续运行。
 */
int main(void)
{
    bk_init();

    BK_LOGI(TAG, "BK7258 bluetooth speaker (ES8311+NS4150B) start!\n");

    if (bluetooth_player_init() != 0)
        BK_LOGE(TAG, "bluetooth player init failed!\n");
     
    return 0;
}
