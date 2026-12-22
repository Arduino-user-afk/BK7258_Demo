/*
 * 蓝牙音箱应用初始化
 */

#include <components/log.h>

#include "bluetooth_player.h"
#include "bt_manager.h"
#include "a2dp_sink.h"

#define TAG "bt_player"

int bluetooth_player_init(void)
{
    int ret;

    // 初始化蓝牙配对、链路密钥存储和自动回连管理
    ret = bt_manager_init();
    if (ret) {
        BK_LOGE(TAG, "bt_manager_init failed, ret=%d\n", ret);
        return ret;
    }

    // 注册 A2DP/AVRCP 回调并启动 SBC 解码播放任务
    ret = a2dp_sink_init();
    if (ret) {
        BK_LOGE(TAG, "a2dp_sink_init failed, ret=%d\n", ret);
        return ret;
    }

    BK_LOGI(TAG, "bluetooth player started, open phone bluetooth and connect\n");
    return 0;
}
