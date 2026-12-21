#ifndef __BLUETOOTH_PLAYER_H__
#define __BLUETOOTH_PLAYER_H__

/*
 * 蓝牙音箱应用入口。
 *
 * 负责初始化经典蓝牙管理（配对/回连/重连）和 A2DP Sink，
 * 手机连接后可把音频通过 ES8311 + NS4150B 播放。
 */

/*
 * 启动蓝牙音箱功能。
 * 返回 0 成功；负数失败。
 */
int bluetooth_player_init(void);

#endif /* __BLUETOOTH_PLAYER_H__ */
