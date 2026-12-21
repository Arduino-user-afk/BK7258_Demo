#ifndef __BT_MANAGER_H__
#define __BT_MANAGER_H__

#include "components/bluetooth/bk_dm_bluetooth_types.h"
#include "components/bluetooth/bk_dm_bt_types.h"
#include "components/bluetooth/bk_dm_bt.h"
#include "components/bluetooth/bk_dm_gap_bt.h"

/*
 * 经典蓝牙通用管理接口。
 *
 * 负责：
 *   - 设置设备名、设备类型（音箱）和可发现/可连接状态；
 *   - 处理 ACL 连接/断开、认证、link key 保存与查询；
 *   - 管理断线重连超时定时器，并把 GAP 事件分发给各 profile 回调。
 */

// 蓝牙工作模式
enum
{
    BT_MNG_MODE_PAIRING = 1,       // 可连接且可被发现，等待手机配对/连接
    BT_MNG_MODE_RECONNECTING,      // 正在回连，不可连接不可发现
    BT_MNG_MODE_CONNECTEED,        // 已连接，不可连接不可发现
    BT_MNG_MODE_CONNECTABLE,       // 可连接但不可发现
};

// 蓝牙链路/业务连接状态
enum
{
    BT_STATE_IDLE = 0,             // 空闲
    BT_STATE_WAIT_FOR_RECONNECT,   // 等待 profile 重连
    BT_STATE_RECONNECTING,         // ACL 回连中
    BT_STATE_LINK_CONNECTED,       // ACL 已连接，profile 尚未就绪
    BT_STATE_PROFILE_CONNECTED,    // A2DP 等业务 profile 已连接
    BT_STATE_KEY_MISSING,          // 认证失败或 link key 丢失
};

// GAP 事件回调：event 为 GAP 事件，param 为对应事件参数
typedef void (*btm_gap_event_cb)(bk_gap_bt_cb_event_t event, bk_bt_gap_cb_param_t *param);
// profile 连接启动回调：remote_addr 为要连接的手机地址
typedef void (*btm_start_profile_connect_cb)(uint8_t *remote_addr);
// profile 断开启动回调：remote_addr 为要断开的手机地址
typedef void (*btm_start_profile_disconnect_cb)(uint8_t *remote_addr);
// 停止回连等待回调：用于取消 profile 侧正在进行的状态等待
typedef void (*btm_stop_profile_connect_cb)(void);

// 各 profile 模块注册到蓝牙管理器的回调集合
typedef struct
{
    btm_gap_event_cb gap_cb;                         // GAP 事件回调
    btm_start_profile_connect_cb start_connect_cb;   // 发起 profile 连接
    btm_stop_profile_connect_cb stop_connect_cb;     // 停止回连等待
    btm_start_profile_disconnect_cb start_disconnect_cb; // 发起 profile 断开
} btm_callback_s;

/*
 * 注册一个 profile 回调集合。
 * cb：调用者填充的回调表。
 * 返回值：0~MAX_PROFILE_NUM-1 表示注册槽位，MAX_PROFILE_NUM 表示已满失败。
 */
int bt_manager_register_callback(btm_callback_s *cb);

/*
 * 启动回连。
 * addr：目标手机蓝牙地址；immediate=1 立即尝试，0 延迟 CONFIG_RECONN_INTERVAL 后尝试。
 * 副作用：切换为回连模式并启动一次性定时器。
 */
void bt_manager_start_reconnect(uint8_t *addr, uint8_t immediate);

/*
 * 切换蓝牙可见/连接模式。
 * mode：BT_MNG_MODE_* 之一。
 */
void bt_manager_set_mode(uint8_t mode);

/*
 * 初始化蓝牙管理器（存储、GAP 回调、设备名、设备类型、扫描参数）。
 * 返回值：0 成功，-1 失败。
 * 副作用：注册 GAP 回调并设置可连接可发现。
 */
int bt_manager_init(void);

// 获取当前蓝牙连接状态 BT_STATE_*
uint8_t bt_manager_get_connect_state(void);

// 更新连接状态，通常由 A2DP 回调在 profile 连接后设置为 BT_STATE_PROFILE_CONNECTED
void bt_manager_set_connect_state(uint8_t state);

// 获取当前正在回连的目标地址（6 字节）
uint8_t *bt_manager_get_reconnect_device(void);

// 获取当前已连接手机地址（6 字节），未连接时全 0
uint8_t *bt_manager_get_connected_device(void);

#endif /* __BT_MANAGER_H__ */
