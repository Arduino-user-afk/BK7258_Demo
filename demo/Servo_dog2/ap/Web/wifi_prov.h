// WiFi 热点配网：启动 bk7258_web，扫描附近 WiFi，连接路由器并保存配置
#ifndef WIFI_PROV_H
#define WIFI_PROV_H

#include <stddef.h>

/* 启动 SoftAP 并尝试连接已保存的 WiFi，上电调用一次 */
void wifi_prov_init(void);

/* 扫描附近 WiFi，结果写入 json 缓冲；成功返回 1，失败返回 0 */
int wifi_prov_scan_json(char *json, size_t size);

/* 连接指定 WiFi（异步），参数合法并已启动连接返回 1，否则返回 0 */
int wifi_prov_connect(const char *ssid, const char *pass);

/* 查询 STA 是否已获取 IP；已连接返回 1，可同时输出 IP 字符串 */
int wifi_prov_is_connected(char *ip, size_t ip_size);

#endif
