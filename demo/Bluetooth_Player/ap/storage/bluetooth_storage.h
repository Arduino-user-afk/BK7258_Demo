#ifndef __BLUETOOTH_STORAGE_H__
#define __BLUETOOTH_STORAGE_H__

#include <stdint.h>

#include "components/bluetooth/bk_dm_bluetooth_types.h"
#include "components/bluetooth/bk_dm_gap_ble_types.h"

/*
 * 蓝牙配对信息存储模块
 *
 * 在 RAM 中维护一份 bt_user_storage_t，并通过 EasyFlash 的 env blob
 * 持久化到 Flash。保存最近 BT_LINKKEY_MAX_SAVE_COUNT 个经典蓝牙设备的
 * 地址、link key 和 A2DP 音量，数组尾部为最新记录。
 */

#define BT_STORAGE_KEY "bluetooth_user_info"   // EasyFlash 环境变量 key 名
#define BT_LINKKEY_MAX_SAVE_COUNT 3            // 最多保存的配对数

// 单个经典蓝牙配对记录
typedef struct __attribute__((packed))
{
    uint8_t addr[6];        // 手机蓝牙地址，小端序
    uint8_t link_key[16];   // 配对生成的 link key
    uint8_t a2dp_volume;    // 最近一次 AVRCP 音量 0~127
} bt_user_storage_elem_linkkey_t;

// 整个蓝牙存储结构，packed 保证 Flash 读写布局固定
typedef struct __attribute__((packed))
{
    bt_user_storage_elem_linkkey_t linkkey[BT_LINKKEY_MAX_SAVE_COUNT]; // 经典蓝牙配对表，末尾最新
#if CONFIG_BLE
    bk_ble_bond_dev_t ble_key[BT_LINKKEY_MAX_SAVE_COUNT]; // BLE 绑定设备信息
    bk_ble_local_keys_t local_keys;                        // BLE 本机密钥
#endif
} bt_user_storage_t;

// 分配 RAM 存储并从 Flash 读取历史数据；返回 0 成功，-1 失败
int32_t bluetooth_storage_init(void);
// 释放 RAM 存储；返回 0
int32_t bluetooth_storage_deinit(void);

/*
 * 按地址查找配对记录下标。
 * addr：手机地址；key：非 NULL 时输出查到的 link key。
 * 返回值：0~BT_LINKKEY_MAX_SAVE_COUNT-1 为下标，-1 未找到或未初始化。
 */
int32_t bluetooth_storage_find_linkkey_info_index(uint8_t *addr, uint8_t *key);

/*
 * 保存/更新一条 link key 记录，并把该记录移到最新位置。
 * addr：手机地址；key：16 字节 link key。
 * 返回值：保存后所在下标，-1 失败。注意：需要另行调用 sync_to_flash 落盘。
 */
int32_t bluetooth_storage_save_linkkey_info(uint8_t *addr, uint8_t *key);

// 删除指定手机地址的配对记录；返回 0
int32_t bluetooth_storage_del_linkkey_info(uint8_t *addr);

// 将已存在的手机记录移动到最新位置（数组尾）；返回 0 成功，-1 失败
int32_t bluetooth_storage_update_to_newest(uint8_t *addr);

/*
 * 获取最新一条有效配对记录。
 * addr：输出手机地址；key：非 NULL 时输出 link key。
 * 返回值：记录下标，-1 表示没有有效记录。
 */
int32_t bluetooth_storage_get_newest_linkkey_info(uint8_t *addr, uint8_t *key);

// 清空 RAM 中所有经典蓝牙配对记录；返回 0
int32_t bluetooth_storage_clean_linkkey_info(void);

// 将 RAM 中的配对/音量信息写入 EasyFlash 并保存；返回 0 成功
int32_t bluetooth_storage_sync_to_flash(void);

// 打印所有配对记录（调试用）；返回 0
int32_t bluetooth_storage_linkkey_debug(void);

/*
 * 查询指定手机的 A2DP 音量。
 * addr：手机地址；volume：非 NULL 时输出 0~127 音量。
 * 返回值：记录下标，-1 未找到。
 */
int32_t bluetooth_storage_find_volume_by_addr(uint8_t *addr, uint8_t *volume);

/*
 * 更新指定手机的 A2DP 音量（仅修改 RAM，需 sync_to_flash 落盘）。
 * 返回值：0 成功，-1 未找到设备。
 */
int32_t bluetooth_storage_save_volume(uint8_t *addr, uint8_t volume);

#if CONFIG_BLE
int32_t bluetooth_storage_save_ble_key_info(bk_ble_bond_dev_t *list, uint32_t count);
int32_t bluetooth_storage_clean_ble_key_info(void);
int32_t bluetooth_storage_read_ble_key_info(bk_ble_bond_dev_t *list, uint32_t *count);

int32_t bluetooth_storage_save_local_key(bk_ble_local_keys_t *key);
int32_t bluetooth_storage_clean_local_key(void);
int32_t bluetooth_storage_read_local_key(bk_ble_local_keys_t *key);
#endif

#endif /* __BLUETOOTH_STORAGE_H__ */
