#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "ui/shore_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化时钟时间源（默认 NTP 模式），启动联网/NTP 同步任务 */
void net_time_init(shore_ui_t *ui);

/* 在 LVGL 主循环中调用：把 RTC 当前时间同步到界面 */
void net_time_tick(void);

/* 切换到 NTP 网络时钟模式，并尽快重新同步一次 */
void net_time_set_ntp(void);

/* 切换到用户自定义时钟模式，并把时间设为当天 minute（0..1439） */
bool net_time_set_manual(uint16_t minute);

/* 是否处于 NTP 模式 */
bool net_time_is_ntp(void);

/* 连接 WiFi STA 并保存凭据，供下次上电自动重连 */
bool net_time_wifi_connect(const char *ssid, const char *pass);

/* 查询 WiFi 是否已获取 IP，可同时输出 IP 字符串 */
bool net_time_wifi_connected(char *ip, size_t size);

/* 立即触发一次 NTP 同步（仅 NTP 模式有效） */
void net_time_request_sync(void);

#ifdef __cplusplus
}
#endif
