/*
 * 海岸时钟串口命令
 *
 * AP 侧 CLI 命令名 shore，在 CP 调试串口输入时需加 ap_cmd 前缀：
 *   ap_cmd shore bay 0|1|2        切换三个海湾场景
 *   ap_cmd shore panorama 0|1     开关全景模式（1 时隐藏潮汐曲线和潮位读数）
 *   ap_cmd shore theme 0|1|2      切换配色（DEEP/SAND/OLED）
 *   ap_cmd shore still 0|1        开关环境动画
 *   ap_cmd shore play 0|1         暂停/继续走时
 *   ap_cmd shore speed <1..1800>  设置走时倍速
 *   ap_cmd shore time <hh> <mm>   设置时间
 *   ap_cmd shore minute <0..1439> 按分钟设置时间
 *   ap_cmd shore status           打印当前配置
 *   ap_cmd shore help             打印用法
 *
 * LVGL 不是线程安全的，CLI 任务只写入一个待处理请求，
 * 由 LVGL 主循环调用 shore_cmd_poll() 真正调用 shore_set()。
 */
#include <os/os.h>
#include <components/log.h>
#include <stdlib.h>
#include "cli.h"
#include "shore_cmd.h"
#include "net_time.h"

#define TAG "shore_cli"

#define CLI_RSP_OK    "CMDRSP:OK\r\n"
#define CLI_RSP_ERROR "CMDRSP:ERROR\r\n"

typedef enum {
    FIELD_NONE = 0,
    FIELD_SPEED,
    FIELD_BAY,
    FIELD_PLAYING,
    FIELD_PANORAMA,
    FIELD_STILL,
    FIELD_THEME,
} shore_field_t;

static shore_ui_t *s_ui;
static volatile int s_field = FIELD_NONE;
static volatile int s_value;

static void apply_field(shore_config_t *c, int field, int value)
{
    switch (field) {
    case FIELD_SPEED:
        c->speed = (uint16_t)value;
        break;
    case FIELD_BAY:
        c->bay = (uint8_t)value;
        break;
    case FIELD_PLAYING:
        c->playing = value != 0;
        break;
    case FIELD_PANORAMA:
        c->panorama = value != 0;
        break;
    case FIELD_STILL:
        c->still = value != 0;
        break;
    case FIELD_THEME:
        c->theme = (shore_theme_t)value;
        break;
    default:
        break;
    }
}

/* 提交一个字段修改；已有请求未处理时返回 false，避免覆盖 */
static bool submit(int field, int value)
{
    if (s_field != FIELD_NONE)
        return false;
    s_value = value;
    s_field = field;
    return true;
}

static void print_status(void)
{
    shore_config_t c = shore_get(s_ui);
    char ip[20] = {0};
    bool connected = net_time_wifi_connected(ip, sizeof(ip));

    BK_LOGI(TAG, "mode=%s time=%02u:%02u minute=%u speed=%u bay=%u theme=%u "
                 "playing=%u panorama=%u still=%u wifi=%s ip=%s\r\n",
            net_time_is_ntp() ? "ntp" : "manual", c.minute / 60, c.minute % 60, c.minute,
            c.speed, c.bay, (unsigned)c.theme, c.playing ? 1 : 0, c.panorama ? 1 : 0,
            c.still ? 1 : 0, connected ? "connected" : "disconnected", connected ? ip : "-");
}

static void cli_shore_cmd(char *buf, int len, int argc, char **argv)
{
    const char *rsp = CLI_RSP_ERROR;
    (void)len;

    if (argc < 2) {
        BK_LOGI(TAG, "usage: shore mode/wifi/time/minute/bay/panorama/.../status\r\n");
        goto exit;
    }
    if (!s_ui) {
        BK_LOGE(TAG, "ui not ready\r\n");
        goto exit;
    }

    const char *sub = argv[1];
    if (os_strcmp(sub, "status") == 0) {
        print_status();
        rsp = CLI_RSP_OK;
    } else if (os_strcmp(sub, "help") == 0) {
        BK_LOGI(TAG, "mode ntp|manual | wifi [ssid pass] | time hh mm | minute 0-1439 | "
                     "sync | bay 0-2 | panorama 0/1 | theme 0-2 | still 0/1 | play 0/1 | "
                     "speed 1-1800 | status\r\n");
        rsp = CLI_RSP_OK;
    } else if (os_strcmp(sub, "mode") == 0) {
        if (argc < 3) {
            BK_LOGE(TAG, "usage: shore mode ntp|manual\r\n");
            goto exit;
        }
        if (os_strcmp(argv[2], "ntp") == 0) {
            net_time_set_ntp();
            BK_LOGI(TAG, "mode=ntp\r\n");
            rsp = CLI_RSP_OK;
        } else if (os_strcmp(argv[2], "manual") == 0) {
            if (net_time_set_manual(shore_get(s_ui).minute)) {
                BK_LOGI(TAG, "mode=manual\r\n");
                rsp = CLI_RSP_OK;
            }
        } else {
            BK_LOGE(TAG, "mode must be ntp or manual\r\n");
        }
    } else if (os_strcmp(sub, "wifi") == 0) {
        if (argc < 4) {
            char ip[20] = {0};
            bool connected = net_time_wifi_connected(ip, sizeof(ip));
            BK_LOGI(TAG, "wifi %s ip=%s\r\n", connected ? "connected" : "disconnected",
                    connected ? ip : "-");
            rsp = CLI_RSP_OK;
        } else if (net_time_wifi_connect(argv[2], argv[3])) {
            rsp = CLI_RSP_OK;
        }
    } else if (os_strcmp(sub, "sync") == 0) {
        net_time_set_ntp();
        net_time_request_sync();
        rsp = CLI_RSP_OK;
    } else if (os_strcmp(sub, "time") == 0) {
        if (argc < 4) {
            BK_LOGE(TAG, "usage: shore time <hh> <mm>\r\n");
            goto exit;
        }
        int hh = atoi(argv[2]), mm = atoi(argv[3]);
        if (hh < 0 || hh > 23 || mm < 0 || mm > 59)
            goto exit;
        if (net_time_set_manual((uint16_t)(hh * 60 + mm)))
            rsp = CLI_RSP_OK;
    } else if (os_strcmp(sub, "minute") == 0) {
        if (argc < 3) {
            BK_LOGE(TAG, "usage: shore minute <0..1439>\r\n");
            goto exit;
        }
        int v = atoi(argv[2]);
        if (v < 0 || v > 1439)
            goto exit;
        if (net_time_set_manual((uint16_t)v))
            rsp = CLI_RSP_OK;
    } else if (argc < 3) {
        BK_LOGE(TAG, "missing value\r\n");
    } else {
        int v = atoi(argv[2]);
        int field = FIELD_NONE;
        bool valid = true;

        if (os_strcmp(sub, "bay") == 0) {
            field = FIELD_BAY;
            valid = v >= 0 && v <= 2;
        } else if (os_strcmp(sub, "panorama") == 0) {
            field = FIELD_PANORAMA;
            valid = v == 0 || v == 1;
        } else if (os_strcmp(sub, "theme") == 0) {
            field = FIELD_THEME;
            valid = v >= 0 && v <= 2;
        } else if (os_strcmp(sub, "still") == 0) {
            field = FIELD_STILL;
            valid = v == 0 || v == 1;
        } else if (os_strcmp(sub, "play") == 0) {
            field = FIELD_PLAYING;
            valid = v == 0 || v == 1;
        } else if (os_strcmp(sub, "speed") == 0) {
            field = FIELD_SPEED;
            valid = v >= 1 && v <= 1800;
        } else {
            BK_LOGE(TAG, "unknown subcommand: %s\r\n", sub);
            goto exit;
        }

        if (!valid) {
            BK_LOGE(TAG, "invalid value\r\n");
            goto exit;
        }
        if (submit(field, v))
            rsp = CLI_RSP_OK;
        else
            BK_LOGW(TAG, "busy, retry later\r\n");
    }

exit:
    os_memcpy(buf, rsp, os_strlen(rsp));
}

static const struct cli_command s_shore_commands[] = {
    {"shore", "shore bay/panorama/theme/still/play/speed/time/minute/status", cli_shore_cmd},
};

void shore_cmd_init(shore_ui_t *ui)
{
    s_ui = ui;
    cli_register_commands(s_shore_commands,
                          (int)(sizeof(s_shore_commands) / sizeof(s_shore_commands[0])));
}

void shore_cmd_poll(void)
{
    int field = s_field;
    if (field == FIELD_NONE || !s_ui)
        return;
    int value = s_value;
    s_field = FIELD_NONE;

    shore_config_t c = shore_get(s_ui);
    apply_field(&c, field, value);
    shore_set(s_ui, c);
}
