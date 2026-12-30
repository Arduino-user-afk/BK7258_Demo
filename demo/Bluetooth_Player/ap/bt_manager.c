#include <components/system.h>
/*
 * 经典蓝牙通用管理模块
 *
 * 负责蓝牙设备名/设备类型配置、可发现与连接模式切换、配对认证、
 * link key 存取以及断线自动回连。A2DP 等 profile 通过注册回调的
 * 方式接收 GAP 事件并参与 profile 建链/断链流程。
 */
#include <os/os.h>
#include <os/mem.h>
#include <os/str.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include "components/bluetooth/bk_dm_bluetooth_types.h"
#include "components/bluetooth/bk_dm_bt_types.h"
#include "components/bluetooth/bk_dm_bt.h"
#include "components/bluetooth/bk_dm_gap_bt.h"
#include "bluetooth_storage.h"
#include "bt_manager.h"
#include "bluetooth_player_config.h"
#include "components/bluetooth/bk_dm_bluetooth.h"

#define TAG "btm"

#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)
#define LOGD(...) BK_LOGD(TAG, ##__VA_ARGS__)

#define MAX_PROFILE_NUM 10

// 蓝牙管理器运行环境
typedef struct
{
    uint8_t mode;                   // 当前工作模式 BT_MNG_MODE_*
    uint8_t connect_state;          // 当前连接状态 BT_STATE_*
    uint8_t manual_enter_pairing;   // 1=用户主动请求进入配对，断开/失败后回到可发现模式
    beken2_timer_t recon_tmr;       // 回连延迟一次性定时器
    uint8_t peer_addr[6];           // 当前已连接手机地址
    uint8_t recon_addr[6];          // 当前回连目标手机地址
    uint8_t tmp_link_key[16];       // 临时 link key，用于配对过程中暂存密钥
} btm_env_s;

static btm_env_s btm_env={0};                       // 全局蓝牙管理状态
static btm_callback_s btm_cbs[MAX_PROFILE_NUM] = {0}; // 已注册 profile 回调表


/*
 * 停止回连等待并通知所有 profile 取消等待。
 * 副作用：停止/销毁回连定时器，依次调用 profile 的 stop_connect_cb。
 */
void bt_stop_reconnect_timeout_check(void)
{
    if (rtos_is_oneshot_timer_init(&btm_env.recon_tmr))
    {
        if (rtos_is_oneshot_timer_running(&btm_env.recon_tmr))
        {
            rtos_stop_oneshot_timer(&btm_env.recon_tmr);
        }
        rtos_deinit_oneshot_timer(&btm_env.recon_tmr);
    }

    for(uint8_t i=0;i<MAX_PROFILE_NUM;i++)
    {
        if(btm_cbs[i].stop_connect_cb)
        {
            btm_cbs[i].stop_connect_cb();
        }
    }
}

/*
 * 主动进入可发现/可配对模式。
 * 副作用：
 *   - 停止回连等待；
 *   - 若正在回连/已连接/业务已连，则先取消连接或断开，再标记 manual_enter_pairing，
 *     等断开事件到来后切换到 PAIRING 模式；
 *   - 空闲状态直接切换 PAIRING 模式。
 */
void bk_bt_enter_pairing_mode(void)
{
    bt_stop_reconnect_timeout_check();

    if (BT_STATE_RECONNECTING == btm_env.connect_state)
    {
        // 取消正在进行的 ACL 回连，断开完成后由 GAP 回调切回可发现
        btm_env.manual_enter_pairing= 1;
        bk_bt_gap_create_conn_cancel(btm_env.recon_addr);
    }
    else if (BT_STATE_LINK_CONNECTED == btm_env.connect_state)
    {
        btm_env.manual_enter_pairing= 1;
        bk_bt_gap_disconnect(btm_env.peer_addr, 0x13);
    }
    else if (BT_STATE_PROFILE_CONNECTED == btm_env.connect_state)
    {
        btm_env.manual_enter_pairing = 1;
        for(int i=0;i<MAX_PROFILE_NUM;i++)
        {
            if(btm_cbs[i].start_disconnect_cb)
            {
                btm_cbs[i].start_disconnect_cb(btm_env.peer_addr);
            }
        }
    }
    else
    {
        bt_manager_set_mode(BT_MNG_MODE_PAIRING);
    }

    btm_env.connect_state = BT_STATE_IDLE;
}

/*
 * 将模式枚举转换为可读字符串，仅用于日志打印。
 */
static char *bt_manager_mode_2_str(uint8_t mode)
{
    switch(mode)
    {
    case BT_MNG_MODE_PAIRING:
        return "paring-connable-inqable";
    case BT_MNG_MODE_RECONNECTING:
        return "reconnectin-conndisable-inqdisable";
    case BT_MNG_MODE_CONNECTEED:
        return "connected-conndisable-inqdisable";
    case BT_MNG_MODE_CONNECTABLE:
        return "connable-inqdisable";
    }
    return "unknow mode";
}


/*
 * 设置蓝牙可连接/可发现模式。
 * mode：BT_MNG_MODE_*。
 * 副作用：调用 GAP 接口更新可见性；模式相同时直接返回避免重复配置。
 */
void bt_manager_set_mode(uint8_t mode)
{
    LOGI("%s: %d -> %d\n", __func__, btm_env.mode, mode);
    LOGI("-> %s \n", bt_manager_mode_2_str(mode));

    if (btm_env.mode == mode) return;

    switch(mode)
    {
    case BT_MNG_MODE_PAIRING:
        bk_bt_gap_set_visibility(BK_BT_CONNECTABLE, BK_BT_DISCOVERABLE);
        break;
    case BT_MNG_MODE_RECONNECTING:
        // 回连期间仍保持可连接可发现，手机点击历史设备或重新扫描都能连上
        bk_bt_gap_set_visibility(BK_BT_CONNECTABLE, BK_BT_DISCOVERABLE);
        break;
    case BT_MNG_MODE_CONNECTEED:
        bk_bt_gap_set_visibility(BK_BT_NON_CONNECTABLE, BK_BT_NON_DISCOVERABLE);
        break;
    case BT_MNG_MODE_CONNECTABLE:
        bk_bt_gap_set_visibility(BK_BT_CONNECTABLE, BK_BT_NON_DISCOVERABLE);
        break;
    default:
        break;
    }

    btm_env.mode = mode;
}

/*
 * 回连延迟定时器超时回调：开始发起回连流程。
 * 副作用：销毁定时器，按顺序调用各 profile start_connect_cb 发起 ACL/业务连接；
 * 若某 profile 进入 WAIT_FOR_RECONNECT 则直接返回，否则标记为 RECONNECTING。
 */
void link_timeout_start_reconnect_timer_hdl(void *param, unsigned int ulparam)
{
    rtos_deinit_oneshot_timer(&btm_env.recon_tmr);

    for(int i=0; i<MAX_PROFILE_NUM; i++)
    {
        if(btm_cbs[i].start_connect_cb)
        {
            btm_cbs[i].start_connect_cb(btm_env.recon_addr);
            if(btm_env.connect_state == BT_STATE_WAIT_FOR_RECONNECT)
            {
                return;
            }
        }
    }
    btm_env.connect_state = BT_STATE_RECONNECTING;
}

/*
 * 启动回连目标手机。
 * addr：6 字节蓝牙地址；immediate：1 立即回连，0 延迟 CONFIG_RECONN_INTERVAL。
 * 副作用：切换 RECONNECTING 模式并启动一次性回连定时器；重复调用在定时器
 * 已初始化时不会重新创建。
 */
void bt_manager_start_reconnect(uint8_t *addr, uint8_t immediate)
{
    uint32_t time_ms = 200;     // immediate=1 时的快速重试延迟，单位 ms

    btm_env.connect_state = BT_STATE_IDLE;

    os_memcpy(btm_env.recon_addr, addr, 6);
    bt_manager_set_mode(BT_MNG_MODE_RECONNECTING);

    if (!immediate)
    {
        time_ms = CONFIG_RECONN_INTERVAL;
    }

    if (!rtos_is_oneshot_timer_init(&btm_env.recon_tmr))
    {
        rtos_init_oneshot_timer(&btm_env.recon_tmr, time_ms, (timer_2handler_t)link_timeout_start_reconnect_timer_hdl, NULL, 0);
        rtos_start_oneshot_timer(&btm_env.recon_tmr);
    }
}

/*
 * 清空回连目标地址并回到空闲状态。
 * 用于连接失败、用户断开后停止继续重连。
 */
static void bt_clear_reconnect_info(void)
{
    os_memset(btm_env.recon_addr, 0, 6);
    btm_env.connect_state = BT_STATE_IDLE;
}


/*
 * GAP 事件总入口（协议栈上下文）。
 * event/param：GAP 事件和参数。
 * 职责：
 *   - 处理 ACL 连接/断开、认证结果、link key 保存与查询；
 *   - 更新连接状态和可见模式，决定继续回连还是进入配对/可连接模式；
 *   - 最后转发事件给所有已注册 profile 的 gap_cb。
 */
void gap_event_cb(bk_gap_bt_cb_event_t event, bk_bt_gap_cb_param_t *param)
{
    switch (event)
    {
        // ACL 断开：主动断开则进入配对模式，异常断开则按策略回连
        case BK_BT_GAP_ACL_DISCONN_CMPL_STAT_EVT:
        {
            uint8_t *addr = param->acl_disconn_cmpl_stat.bda;
            LOGI("Disconnected from %x %x %x %x %x %x, reason 0x%02x \r\n", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0], param->acl_disconn_cmpl_stat.reason);
            //bk_bt_gap_set_visibility(BK_BT_CONNECTABLE, BK_BT_DISCOVERABLE);

            if (btm_env.manual_enter_pairing)
            {
                bt_manager_set_mode(BT_MNG_MODE_PAIRING);
                btm_env.manual_enter_pairing = 0;
                break;
            }

            if (BK_BT_STATUS_CON_TERM_BY_LOCAL_HOST == param->acl_disconn_cmpl_stat.reason
                && BT_STATE_PROFILE_CONNECTED == btm_env.connect_state) {
                // 未由用户主动进入配对却被本机协议栈断开（切换音乐 App、A2DP 重配常见），
                // 保留配对信息并立即重连，避免进入配对模式后忘记设备
                LOGI("local host disconnect while connected, reconnect immediately\n");
                bt_manager_start_reconnect(addr, 1);
            } else if ((BK_BT_STATUS_REMOTE_USER_TERM_CON == param->acl_disconn_cmpl_stat.reason || BK_BT_STATUS_CON_TERM_BY_LOCAL_HOST == param->acl_disconn_cmpl_stat.reason)
                && (BT_STATE_PROFILE_CONNECTED == btm_env.connect_state || BT_STATE_KEY_MISSING == btm_env.connect_state))
            {
                os_memset(btm_env.peer_addr, 0, 6);
                bt_clear_reconnect_info();
#if 1
                bluetooth_storage_sync_to_flash();
                LOGI("%s sync to flash done\n", __func__);
#endif
                // 断开后恢复可发现可连接，方便手机重新扫描或点击历史设备连接
                bt_manager_set_mode(BT_MNG_MODE_PAIRING);
            }
            else //if (BK_BT_STATUS_CON_TIMEOUT == cb->acl_disconn_cmpl_stat.reason)
            {
                bt_manager_start_reconnect(addr, 1);
            }
        }
        break;

        // ACL 连接完成/失败：成功更新连接状态，失败决定继续回连或重新配对
        case BK_BT_GAP_ACL_CONN_CMPL_STAT_EVT:
        {
            uint8_t *addr = param->acl_conn_cmpl_stat.bda;
            if (0 == param->acl_conn_cmpl_stat.stat)
            {
                LOGI("Connected to %02x:%02x:%02x:%02x:%02x:%02x\n", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
                os_memcpy(btm_env.peer_addr, addr, 6);
                btm_env.connect_state = BT_STATE_LINK_CONNECTED;
                bt_manager_set_mode(BT_MNG_MODE_CONNECTEED);
            }
            else
            {
                LOGI("Connect the %02x:%02x:%02x:%02x:%02x:%02x Failed, status 0x%02x\n", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0],param->acl_conn_cmpl_stat.stat);

                if (btm_env.manual_enter_pairing)
                {
                    bt_manager_set_mode(BT_MNG_MODE_PAIRING);
                    btm_env.manual_enter_pairing = 0;
                    break;
                }

                if ((BK_BT_STATUS_PAGE_TIMEOUT == param->acl_conn_cmpl_stat.stat || BK_BT_STATUS_CON_ALREADY_EXISTS == param->acl_conn_cmpl_stat.stat || BK_BT_STATUS_UNKNOWN_CONNECTION_ID == param->acl_conn_cmpl_stat.stat)
                    && (BT_STATE_RECONNECTING == btm_env.connect_state))
                {
                    bt_manager_start_reconnect(addr, 0);
                }
                else
                {
                    bt_clear_reconnect_info();
                    bt_manager_set_mode(BT_MNG_MODE_PAIRING);
                }
            }
        }
        break;

        // 配对认证结果：密钥缺失/认证失败时删除旧记录，等待重新配对
        case BK_BT_GAP_AUTH_CMPL_EVT:
    {
        uint8_t *addr = param->auth_cmpl.bda;
        if (0 == param->auth_cmpl.stat)
        {
            LOGI("(%02x:%02x:%02x:%02x:%02x:%02x)authentication success\n", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
        }
        else
        {
            if (BK_BT_STATUS_PIN_MISSING == param->auth_cmpl.stat || BK_BT_STATUS_AUTH_FAILURE == param->auth_cmpl.stat)
            {
                // 密钥失效：删除旧记录并立即回到可发现配对模式，避免卡在回连流程
                bluetooth_storage_del_linkkey_info(addr);
                bluetooth_storage_sync_to_flash();
                btm_env.connect_state = BT_STATE_KEY_MISSING;
                bt_clear_reconnect_info();
                bt_manager_set_mode(BT_MNG_MODE_PAIRING);
            }
            LOGI("(%02x:%02x:%02x:%02x:%02x:%02x)authentication failed, status: 0x%02x\n", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0],param->auth_cmpl.stat);
        }
    }
    break;

    // 新 link key 产生：保存到配对表并同步 Flash
    case BK_BT_GAP_LINK_KEY_NOTIF_EVT:
    {
        LOGI("%s recv linkkey %02X:%02X:%02X:%02X:%02X:%02X\n", __func__,
                  param->link_key_notif.bda[5],
                  param->link_key_notif.bda[4],
                  param->link_key_notif.bda[3],
                  param->link_key_notif.bda[2],
                  param->link_key_notif.bda[1],
                  param->link_key_notif.bda[0]);

        uint8_t log_buff[16 * 2 + 10] = {0};
        for (int i = 0; i < sizeof(param->link_key_notif.link_key); ++i)
        {
            sprintf((char *)(log_buff + i * 2), "%02X", param->link_key_notif.link_key[i]);
        }

        LOGI("%s %s\n", __func__, log_buff);

        int ret = bluetooth_storage_save_linkkey_info(param->link_key_notif.bda, param->link_key_notif.link_key);
        // s_a2dp_vol = DEFAULT_A2DP_VOLUME;
        // bluetooth_storage_save_volume(param->link_key_notif.bda, s_a2dp_vol);

        if (ret <= 0)
        {
            LOGE("%s save link key fail %02X:%02X:%02X:%02X:%02X:%02X\n", __func__,
                      param->link_key_notif.bda[5],
                      param->link_key_notif.bda[4],
                      param->link_key_notif.bda[3],
                      param->link_key_notif.bda[2],
                      param->link_key_notif.bda[1],
                      param->link_key_notif.bda[0]);
        }
        else
        {
            bluetooth_storage_update_to_newest(param->link_key_notif.bda);
#if 1
            bluetooth_storage_sync_to_flash();
            LOGI("%s sync to flash done\n", __func__);
#endif
        }

    }
    break;

    // 协议栈查询 link key：优先从存储查，找不到再用临时 key 兜底
    case BK_BT_GAP_LINK_KEY_REQ_EVT:
    {
        uint8_t *addr = param->link_key_req.bda;
        bk_bt_linkkey_storage_t tmp;
        int ret = 0;
        uint8_t zero_linkkey[16] = {0};
        uint8_t ff_linkkey[16] = {0};
        uint8_t found_key = 0;

        memset(&tmp, 0, sizeof(tmp));
        memcpy(tmp.addr, addr, sizeof(tmp.addr));

        os_memset(ff_linkkey, 0xff, sizeof(ff_linkkey));

        ret = bluetooth_storage_find_linkkey_info_index(addr, tmp.link_key);

        if (ret >= 0)
        {
            LOGI("%s found link key %02X:%02X:%02X:%02X:%02X:%02X\n", __func__,
                      addr[5],
                      addr[4],
                      addr[3],
                      addr[2],
                      addr[1],
                      addr[0]);

            uint8_t log_buff[16 * 2 + 10] = {0};
            for (int i = 0; i < sizeof(tmp.link_key); ++i)
            {
                sprintf((char *)(log_buff + i * 2), "%02X", tmp.link_key[i]);
            }

            LOGI("%s %s\n", __func__, log_buff);

            found_key = 1;
        }
        else if(os_memcmp(btm_env.tmp_link_key, zero_linkkey, sizeof(btm_env.tmp_link_key)) &&
                        os_memcmp(btm_env.tmp_link_key, ff_linkkey, sizeof(btm_env.tmp_link_key)))
        {
            LOGI("%s use tmp linkkey\n", __func__);
            os_memcpy(tmp.link_key, btm_env.tmp_link_key, sizeof(btm_env.tmp_link_key));
            found_key = 1;
        }

        if(found_key)
        {
            bk_bt_gap_linkkey_reply(1, &tmp);
        }
        else
        {
            LOGI("%s not found link key in storage %02X:%02X:%02X:%02X:%02X:%02X\n", __func__,
                      addr[5],
                      addr[4],
                      addr[3],
                      addr[2],
                      addr[1],
                      addr[0]);

            memset(tmp.link_key, 0, sizeof(tmp.link_key));

            bk_bt_gap_linkkey_reply(0, &tmp);
        }
    }
    break;

    default:
        break;
    }

    for(int i=0;i<MAX_PROFILE_NUM;i++)
    {
        if(btm_cbs[i].gap_cb != NULL)
        {
            btm_cbs[i].gap_cb(event, param);
        }
    }
}

/*
 * 初始化经典蓝牙管理器。
 * 返回值：0 成功，-1 存储初始化失败。
 * 副作用：
 *   - 初始化 Flash 配对信息存储；
 *   - 清空运行状态和回调表，注册 GAP 回调；
 *   - 设置设备类型为音箱、广播名为 BLUETOOTH_PLAYER_NAME_MAC；
 *   - 默认进入可连接可发现模式并配置扫描参数/连接超时。
 */
int bt_manager_init()
{
    LOGI("%s\r\n", __func__);
    int ret = 0;
    ret = bluetooth_storage_init();

    if (ret)
    {
        LOGE("%s bluetooth_storage_init err %d\n", __func__, ret);
        return -1;
    }
    os_memset(&btm_env, 0, sizeof(btm_env_s));
    os_memset(&btm_cbs, 0, sizeof(btm_cbs));
    bk_bt_gap_register_callback(gap_event_cb);
    bk_bt_gap_set_device_class(COD_SOUNDBAR);       // 设备类型声明为音箱，便于手机识别
    uint8_t bt_mac[6];                              // 本机蓝牙 MAC，用于生成唯一广播名
    char local_name[30] = {0};                      // 广播名缓冲：前缀 + MAC 后 3 字节
    bk_bluetooth_get_address((uint8_t *)bt_mac);
    snprintf(local_name, 30, "%s_%02x%02x%02x", BLUETOOTH_PLAYER_NAME, bt_mac[2], bt_mac[1], bt_mac[0]);
    bk_bt_gap_set_local_name((uint8_t *)local_name, os_strlen(local_name));

    bk_bt_gap_set_visibility(BK_BT_CONNECTABLE, BK_BT_DISCOVERABLE);

    bk_bt_gap_set_page_timeout(CONFIG_PAGE_TIMEOUT);
    bk_bt_gap_set_page_scan_activity(PAGE_SCAN_INTV, PAGE_SCAN_WIN);
    return 0;
}

/*
 * 注册 profile 回调。
 * cb：回调集合指针；返回值：成功返回槽位下标 0~MAX_PROFILE_NUM-1，
 * 已满返回 MAX_PROFILE_NUM。
 * 副作用：写入第一个空槽位。
 */
int bt_manager_register_callback(btm_callback_s *cb)
{
    int i=0;
    for(;i<MAX_PROFILE_NUM;i++)
    {
        if(
            btm_cbs[i].gap_cb == NULL
            && btm_cbs[i].start_connect_cb == NULL
            && btm_cbs[i].stop_connect_cb == NULL
        )
        {
            btm_cbs[i].gap_cb = cb->gap_cb;
            btm_cbs[i].start_connect_cb = cb->start_connect_cb;
            btm_cbs[i].stop_connect_cb = cb->stop_connect_cb;
            return i;
        }
    }
    LOGE("%s, callback max resource, reg fail !! \n", __func__);
    return MAX_PROFILE_NUM;
}

// 获取当前连接状态 BT_STATE_*
uint8_t bt_manager_get_connect_state()
{
    return btm_env.connect_state;
}

// 更新连接状态，供 profile 在 A2DP 等业务连接后调用
void bt_manager_set_connect_state(uint8_t state)
{
    btm_env.connect_state = state;
}

// 获取当前回连目标地址（6 字节）
uint8_t* bt_manager_get_reconnect_device()
{
    return btm_env.recon_addr;
}

// 获取当前已连接手机地址（6 字节）
uint8_t* bt_manager_get_connected_device()
{
    return btm_env.peer_addr;
}

// 设置临时 link key，用于配对过程中协议栈查询 link key 时兜底
void bt_manager_set_tmp_linkkey(uint8_t *addr, uint8_t *linkkey)
{
    LOGI("%s set tmp linkkey\n", __func__);
    os_memcpy(btm_env.tmp_link_key, linkkey, sizeof(btm_env.tmp_link_key));
}
