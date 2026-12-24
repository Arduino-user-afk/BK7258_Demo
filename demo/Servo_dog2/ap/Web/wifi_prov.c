/*
 * WiFi 配网：
 *   1. 首次上电或未保存配置时启动 bk7258_web SoftAP（192.168.4.1）；
 *   2. 网页提交 SSID/密码后以 STA 模式连接路由器并保存到 EasyFlash；
 *   3. STA 获取 IP 后自动关闭 SoftAP，设备只作为路由器下的 STA 运行；
 *   4. 已保存配置时上电直接连接路由器，不再创建热点；连接超时才回退到热点配网。
 */
#include "wifi_prov.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <components/event.h>
#include <components/log.h>
#include <components/netif.h>
#include <easyflash.h>
#include <modules/wifi.h>
#include <modules/wifi_types.h>
#include <os/os.h>

#define TAG "wifi_prov"

#define AP_SSID         "bk7258_web"
#define AP_IP           "192.168.4.1"
#define AP_MASK         "255.255.255.0"

#define SCAN_MAX_AP     20          // 最多保存 20 个扫描结果，避免网页 JSON 过大
#define SAVE_KEY        "wifi_cfg"
#define SAVE_MAGIC      0x57494649  // "WIFI"

typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t sec;
} ap_item_t;

typedef struct {
    uint32_t magic;
    char ssid[33];
    char pass[65];
} wifi_save_t;

static ap_item_t s_aps[SCAN_MAX_AP];
static int s_ap_count;
static volatile uint8_t s_scan_done;
static uint8_t s_scan_cb_registered;
static volatile bool s_ap_running;      // SoftAP 是否已启动
static beken_thread_t s_monitor_task;   // STA 连接监控/切换任务

static bk_err_t scan_done_cb(void *arg, event_module_t mod, int id, void *data)
{
    wifi_scan_result_t result = {0};
    (void)arg;
    (void)mod;
    (void)id;
    (void)data;

    s_ap_count = 0;
    if (bk_wifi_scan_get_result(&result) == BK_OK) {
        for (int i = 0; i < result.ap_num && s_ap_count < SCAN_MAX_AP; i++) {
            char ssid[33];
            bool dup = false;

            memcpy(ssid, result.aps[i].ssid, 32);
            ssid[32] = '\0';
            if (ssid[0] == '\0')
                continue;
            for (int j = 0; j < s_ap_count; j++) {
                if (strcmp(s_aps[j].ssid, ssid) == 0) {
                    dup = true;
                    break;
                }
            }
            if (dup)
                continue;
            snprintf(s_aps[s_ap_count].ssid, sizeof(s_aps[s_ap_count].ssid), "%s", ssid);
            s_aps[s_ap_count].rssi = (int8_t)result.aps[i].rssi;
            s_aps[s_ap_count].sec = (uint8_t)result.aps[i].security;
            s_ap_count++;
        }
        bk_wifi_scan_free_result(&result);
    }

    // 按信号从强到弱排序，手机页面优先显示信号好的热点
    for (int i = 0; i < s_ap_count; i++) {
        for (int j = i + 1; j < s_ap_count; j++) {
            if (s_aps[j].rssi > s_aps[i].rssi) {
                ap_item_t tmp = s_aps[i];
                s_aps[i] = s_aps[j];
                s_aps[j] = tmp;
            }
        }
    }
    s_scan_done = 1;
    return BK_OK;
}

static size_t json_escape(char *dst, size_t dst_size, const char *src)
{
    size_t n = 0;

    for (; *src && n + 2 < dst_size; src++) {
        unsigned char c = (unsigned char)*src;

        if (c == '"' || c == '\\') {
            dst[n++] = '\\';
            dst[n++] = (char)c;
        } else if (c == '\n') {
            dst[n++] = '\\';
            dst[n++] = 'n';
        } else if (c == '\r') {
            dst[n++] = '\\';
            dst[n++] = 'r';
        } else if (c == '\t') {
            dst[n++] = '\\';
            dst[n++] = 't';
        } else if (c >= 0x20) {
            dst[n++] = (char)c;
        }
    }
    dst[n] = '\0';
    return n;
}

int wifi_prov_scan_json(char *json, size_t size)
{
    size_t used = 0;
    bk_err_t ret;
    int n;

    if (!json || size < 8)
        return 0;

    if (!s_scan_cb_registered) {
        ret = bk_event_register_cb(EVENT_MOD_WIFI, EVENT_WIFI_SCAN_DONE, scan_done_cb, NULL);
        if (ret != BK_OK) {
            BK_LOGE(TAG, "register scan cb failed, ret=%d\r\n", ret);
            return 0;
        }
        s_scan_cb_registered = 1;
    }

    s_scan_done = 0;
    ret = bk_wifi_scan_start(NULL);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "scan start failed, ret=%d\r\n", ret);
        return 0;
    }

    // 等待扫描完成事件，最多等 8s
    for (int i = 0; i < 80 && !s_scan_done; i++)
        rtos_delay_milliseconds(100);
    if (!s_scan_done) {
        BK_LOGW(TAG, "scan timeout\r\n");
        return 0;
    }

    n = snprintf(json + used, size - used, "[");
    if (n < 0 || (size_t)n >= size - used)
        return 0;
    used += (size_t)n;

    for (int i = 0; i < s_ap_count; i++) {
        char esc[160];

        json_escape(esc, sizeof(esc), s_aps[i].ssid);
        n = snprintf(json + used, size - used, "%s{\"ssid\":\"%s\",\"rssi\":%d,\"sec\":%u}",
                     i ? "," : "", esc, (int)s_aps[i].rssi, (unsigned int)s_aps[i].sec);
        if (n < 0 || (size_t)n >= size - used)
            break;
        used += (size_t)n;
    }
    n = snprintf(json + used, size - used, "]");
    if (n > 0 && (size_t)n < size - used)
        used += (size_t)n;
    return 1;
}

static void save_credentials(const char *ssid, const char *pass)
{
    wifi_save_t cfg;
    wifi_save_t old;
    size_t saved = 0;

    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = SAVE_MAGIC;
    snprintf(cfg.ssid, sizeof(cfg.ssid), "%s", ssid);
    snprintf(cfg.pass, sizeof(cfg.pass), "%s", pass);
    if (easyflash_init() != EF_NO_ERR) {
        BK_LOGW(TAG, "easyflash init failed\r\n");
        return;
    }
    // 配置没变化时不重复写 Flash，减少每次上电的擦写
    if (ef_get_env_blob(SAVE_KEY, &old, sizeof(old), &saved) == sizeof(old) &&
        saved == sizeof(old) && memcmp(&old, &cfg, sizeof(cfg)) == 0)
        return;
    if (ef_set_env_blob(SAVE_KEY, &cfg, sizeof(cfg)) == EF_NO_ERR &&
        ef_save_env() == EF_NO_ERR) {
        BK_LOGI(TAG, "wifi credentials saved\r\n");
    } else {
        BK_LOGW(TAG, "save wifi credentials failed\r\n");
    }
}

/* 启动 STA 连接，不写 Flash，供配网页面和上电自动回连共用 */
static int start_sta(const char *ssid, const char *pass)
{
    wifi_sta_config_t sta = WIFI_DEFAULT_STA_CONFIG();
    bk_err_t ret;

    if (!ssid || ssid[0] == '\0' || strlen(ssid) > 32 || !pass || strlen(pass) > 64) {
        BK_LOGE(TAG, "invalid ssid/password\r\n");
        return 0;
    }

    // 重新配网时先停掉旧的 STA 连接，再写入新配置
    bk_wifi_sta_stop();
    memset(sta.ssid, 0, sizeof(sta.ssid));
    memset(sta.password, 0, sizeof(sta.password));
    strncpy(sta.ssid, ssid, sizeof(sta.ssid) - 1);
    strncpy(sta.password, pass, sizeof(sta.password) - 1);

    ret = bk_wifi_sta_set_config(&sta);
    if (ret == BK_OK)
        ret = bk_wifi_sta_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "sta connect start failed, ret=%d\r\n", ret);
        return 0;
    }
    BK_LOGI(TAG, "connecting ssid=%s\r\n", ssid);
    return 1;
}

static bool sta_get_ip(char *ip, size_t ip_size)
{
    netif_ip4_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    if (bk_netif_get_ip4_config(NETIF_IF_STA, &cfg) != BK_OK)
        return false;
    if (cfg.ip[0] == '\0' || strcmp(cfg.ip, "0.0.0.0") == 0)
        return false;
    if (ip && ip_size > 0)
        snprintf(ip, ip_size, "%s", cfg.ip);
    return true;
}

static void start_ap(void);

static void stop_ap(void)
{
    if (!s_ap_running)
        return;
    if (bk_wifi_ap_stop() == BK_OK) {
        s_ap_running = false;
        BK_LOGI(TAG, "softap stopped\r\n");
    } else {
        BK_LOGW(TAG, "softap stop failed\r\n");
    }
}

/*
 * 监控 STA 连接结果：
 * - 连接成功：如果热点还在，给网页 3 秒显示 IP 后关闭热点；
 * - 15 秒仍未连接：没有热点时回退启动热点，方便重新配网。
 */
static void wifi_monitor_task(void *arg)
{
    bool connected = false;

    (void)arg;
    for (int i = 0; i < 150; i++) {
        if (sta_get_ip(NULL, 0)) {
            connected = true;
            break;
        }
        rtos_delay_milliseconds(100);
    }

    if (connected) {
        if (s_ap_running) {
            rtos_delay_milliseconds(3000);   // 留时间让配网页显示 STA IP
            stop_ap();
        }
    } else if (!s_ap_running) {
        BK_LOGW(TAG, "sta connect timeout, fallback to softap\r\n");
        start_ap();
    }

    s_monitor_task = NULL;
    rtos_delete_thread(NULL);
}

static void start_monitor(void)
{
    if (s_monitor_task)
        return;
    // 配网状态轮询不应与 CPU0 上的舵机 PWM 共用调度核。
    if (rtos_core1_create_thread(&s_monitor_task, BEKEN_DEFAULT_WORKER_PRIORITY, "wifi_mon",
                                 wifi_monitor_task, 3072, NULL) != kNoErr) {
        s_monitor_task = NULL;
        BK_LOGW(TAG, "create wifi monitor task failed\r\n");
    }
}

int wifi_prov_connect(const char *ssid, const char *pass)
{
    if (!start_sta(ssid, pass))
        return 0;
    save_credentials(ssid, pass);
    start_monitor();
    return 1;
}

int wifi_prov_is_connected(char *ip, size_t ip_size)
{
    return sta_get_ip(ip, ip_size) ? 1 : 0;
}

static void start_ap(void)
{
    wifi_ap_config_t ap = WIFI_DEFAULT_AP_CONFIG();
    netif_ip4_config_t ip;
    bk_err_t ret;

    memset(&ip, 0, sizeof(ip));
    snprintf(ip.ip, sizeof(ip.ip), "%s", AP_IP);
    snprintf(ip.mask, sizeof(ip.mask), "%s", AP_MASK);
    snprintf(ip.gateway, sizeof(ip.gateway), "%s", AP_IP);
    snprintf(ip.dns, sizeof(ip.dns), "%s", AP_IP);
    ret = bk_netif_set_ip4_config(NETIF_IF_AP, &ip);
    if (ret != BK_OK)
        BK_LOGE(TAG, "set ap ip failed, ret=%d\r\n", ret);

    memset(ap.ssid, 0, sizeof(ap.ssid));
    memset(ap.password, 0, sizeof(ap.password));
    strncpy(ap.ssid, AP_SSID, sizeof(ap.ssid) - 1);
    ap.security = WIFI_SECURITY_NONE;   // 配网热点不设密码
    ap.channel = 1;
    ap.max_con = 4;

    ret = bk_wifi_ap_set_config(&ap);
    if (ret == BK_OK)
        ret = bk_wifi_ap_start();
    if (ret == BK_OK) {
        s_ap_running = true;
        BK_LOGI(TAG, "softap started: ssid=%s ip=%s\r\n", AP_SSID, AP_IP);
    } else {
        BK_LOGE(TAG, "softap start failed, ret=%d\r\n", ret);
    }
}

void wifi_prov_init(void)
{
    wifi_save_t cfg;
    size_t saved = 0;
    bool has_saved = false;

    if (easyflash_init() == EF_NO_ERR &&
        ef_get_env_blob(SAVE_KEY, &cfg, sizeof(cfg), &saved) == sizeof(cfg) &&
        saved == sizeof(cfg) && cfg.magic == SAVE_MAGIC &&
        cfg.ssid[0] != '\0')
        has_saved = true;

    if (has_saved) {
        // 已配网：直接连接路由器，不创建热点；超时未连上再回退热点配网
        BK_LOGI(TAG, "auto connect saved ssid=%s\r\n", cfg.ssid);
        if (start_sta(cfg.ssid, cfg.pass))
            start_monitor();
        else
            start_ap();
    } else {
        start_ap();
    }
}
