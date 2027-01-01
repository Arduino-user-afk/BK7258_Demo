/*
 * 时钟时间源管理：
 *   - 默认 NTP 模式：联网后调用 ntp_sync_to_rtc() 校准 RTC，之后每小时重新同步；
 *   - 用户自定义模式：串口设置时间后写入 RTC 并停止 NTP 覆盖，时间按 RTC 自然走时；
 *   - 界面通过 net_time_tick() 每秒读取 RTC 更新 shore_ui 的分钟数。
 * 复用 SDK 的 time.c / ntp.c（在 CMakeLists.txt 中显式加入），
 * 不开启 CONFIG_NTP_SYNC_RTC，避免 SDK 自带任务与这里同时调用不可重入的 NTP。
 */
#include <components/log.h>
#include <components/netif.h>
#include <easyflash.h>
#include <modules/wifi.h>
#include <modules/wifi_types.h>
#include <os/os.h>
#include <stdio.h>
#include <string.h>

#include "net_time.h"
#include "time/ntp.h"
#include "time/time.h"

#define TAG "net_time"

/*
 * 用户可在此填写 WiFi 名称和密码（留空则使用串口 wifi 命令保存到 EasyFlash 的凭据）。
 * 填写后上电会自动连接并 NTP 校时；未联网时按用户自定义时钟（默认 20:41）走时。
 */
#define WIFI_SSID       "KY-7789"
#define WIFI_PASS       "1234567890"

#define SAVE_KEY        "wifi_cfg"
#define SAVE_MAGIC      0x57494649  // "WIFI"
#define SYNC_PERIOD_MS  3600000U    // NTP 每小时重新同步一次
#define RETRY_MS        5000U       // 同步失败重试间隔

typedef struct {
    uint32_t magic;
    char ssid[33];
    char pass[65];
} wifi_save_t;

static shore_ui_t *s_ui;
static volatile bool s_mode_ntp = true;   // 默认使用 NTP 时钟
static volatile bool s_valid;            // RTC 时间是否可作为界面时间
static volatile bool s_synced;           // 是否成功同步过 NTP
static volatile bool s_force_sync;       // 请求立即同步
static bool s_sta_started;

static bool sta_connected(char *ip, size_t size)
{
    netif_ip4_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    if (bk_netif_get_ip4_config(NETIF_IF_STA, &cfg) != BK_OK)
        return false;
    if (cfg.ip[0] == '\0' || strcmp(cfg.ip, "0.0.0.0") == 0)
        return false;
    if (ip && size > 0)
        snprintf(ip, size, "%s", cfg.ip);
    return true;
}

static bool start_sta(const char *ssid, const char *pass)
{
    wifi_sta_config_t sta = WIFI_DEFAULT_STA_CONFIG();
    bk_err_t ret;

    if (!ssid || ssid[0] == '\0' || strlen(ssid) > 32 || !pass || strlen(pass) > 64) {
        BK_LOGE(TAG, "invalid ssid/password\r\n");
        return false;
    }

    bk_wifi_sta_stop();
    memset(sta.ssid, 0, sizeof(sta.ssid));
    memset(sta.password, 0, sizeof(sta.password));
    strncpy(sta.ssid, ssid, sizeof(sta.ssid) - 1);
    strncpy(sta.password, pass, sizeof(sta.password) - 1);

    ret = bk_wifi_sta_set_config(&sta);
    if (ret == BK_OK)
        ret = bk_wifi_sta_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "sta start failed, ret=%d\r\n", ret);
        return false;
    }
    s_sta_started = true;
    BK_LOGI(TAG, "connecting ssid=%s\r\n", ssid);
    return true;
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
    if (ef_get_env_blob(SAVE_KEY, &old, sizeof(old), &saved) == sizeof(old) &&
        saved == sizeof(old) && memcmp(&old, &cfg, sizeof(cfg)) == 0)
        return;
    if (ef_set_env_blob(SAVE_KEY, &cfg, sizeof(cfg)) == EF_NO_ERR &&
        ef_save_env() == EF_NO_ERR)
        BK_LOGI(TAG, "wifi credentials saved\r\n");
    else
        BK_LOGW(TAG, "save wifi credentials failed\r\n");
}

static bool load_credentials(wifi_save_t *cfg)
{
    size_t saved = 0;

    memset(cfg, 0, sizeof(*cfg));
    if (easyflash_init() != EF_NO_ERR)
        return false;
    if (ef_get_env_blob(SAVE_KEY, cfg, sizeof(*cfg), &saved) != sizeof(*cfg) ||
        saved != sizeof(*cfg) || cfg->magic != SAVE_MAGIC || cfg->ssid[0] == '\0')
        return false;
    return true;
}

static bool rtc_is_plausible(void)
{
    // 2023-11-14 之后的时间才认为 RTC 已被校准过
    return timestamp_get() > 1700000000;
}

/* 只写 RTC 的当天时:分（秒清零），不改动模式 */
static bool set_rtc_minute(uint16_t minute)
{
    struct tm tm;
    time_t now;

    if (minute >= 1440 || datetime_get(&tm) != 0)
        return false;
    now = timestamp_get();
    if (now < 0)
        now = 0;
    now -= tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
    now += (time_t)minute * 60;
    return datetime_set(now) == 0;
}

static void sync_task(void *arg)
{
    uint32_t last_sync = 0;
    bool was_connected = false;
    wifi_save_t cfg;

    (void)arg;

    // 上电优先使用代码里填写的 WiFi，否则连接 EasyFlash 保存的凭据
    if (WIFI_SSID[0] != '\0') {
        if (start_sta(WIFI_SSID, WIFI_PASS))
            save_credentials(WIFI_SSID, WIFI_PASS);
    } else if (load_credentials(&cfg)) {
        start_sta(cfg.ssid, cfg.pass);
    }

    while (1) {
        char ip[20] = {0};
        bool connected = sta_connected(ip, sizeof(ip));

        if (connected != was_connected) {
            if (connected)
                BK_LOGI(TAG, "wifi connected, ip=%s\r\n", ip);
            else
                BK_LOGW(TAG, "wifi disconnected\r\n");
            was_connected = connected;
        }

        if (s_mode_ntp && connected) {
            uint32_t now = rtos_get_time();

            if (!s_synced || s_force_sync || (uint32_t)(now - last_sync) >= SYNC_PERIOD_MS) {
                s_force_sync = false;
                if (ntp_sync_to_rtc() > 0) {
                    s_synced = true;
                    s_valid = true;
                    last_sync = rtos_get_time();
                    BK_LOGI(TAG, "ntp sync ok\r\n");
                } else {
                    BK_LOGW(TAG, "ntp sync failed, retry 5s\r\n");
                    rtos_delay_milliseconds(RETRY_MS);
                    continue;
                }
            }
        }
        rtos_delay_milliseconds(1000);   // 每秒检查连接和同步周期
    }
}

void net_time_init(shore_ui_t *ui)
{
    s_ui = ui;
    s_mode_ntp = true;      // 默认尝试 NTP，联网同步成功后切换为网络时钟
    s_synced = false;
    s_force_sync = false;

    // RTC 未校准时先写入默认用户时间 20:41，离线时按用户时钟正常走时
    if (!rtc_is_plausible())
        set_rtc_minute(1241);
    s_valid = true;

    if (rtos_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "net_time",
                           sync_task, 4096, NULL) != BK_OK)
        BK_LOGE(TAG, "create net_time task failed\r\n");
}

void net_time_tick(void)
{
    struct tm tm;

    if (!s_ui || !s_valid)
        return;
    if (datetime_get(&tm) != 0)
        return;

    shore_config_t c = shore_get(s_ui);
    // 暂停或加速模拟时由 shore_ui 自己走时，不用 RTC 覆盖
    if (!c.playing || c.speed != 1)
        return;

    uint16_t m = (uint16_t)((tm.tm_hour * 60 + tm.tm_min) % 1440);
    if (m != c.minute) {
        c.minute = m;
        shore_set(s_ui, c);
    }
}

void net_time_set_ntp(void)
{
    s_mode_ntp = true;
    s_force_sync = true;
}

bool net_time_set_manual(uint16_t minute)
{
    if (!set_rtc_minute(minute))
        return false;
    s_mode_ntp = false;
    s_synced = false;
    s_valid = true;
    BK_LOGI(TAG, "manual time %02u:%02u\r\n", minute / 60, minute % 60);
    return true;
}

bool net_time_is_ntp(void)
{
    // 未成功联网校时前仍按用户自定义时钟模式运行
    return s_mode_ntp && s_synced;
}

bool net_time_wifi_connect(const char *ssid, const char *pass)
{
    if (!start_sta(ssid, pass))
        return false;
    save_credentials(ssid, pass);
    s_mode_ntp = true;
    s_force_sync = true;
    return true;
}

bool net_time_wifi_connected(char *ip, size_t size)
{
    return sta_connected(ip, size);
}

void net_time_request_sync(void)
{
    if (s_mode_ntp)
        s_force_sync = true;
}
