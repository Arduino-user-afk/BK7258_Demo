/*
 * 本地音乐播放网页服务：
 *   1. 启动 SoftAP 热点 bk7258_music，默认地址 192.168.4.1；
 *   2. GET / 返回内嵌的 web.html；
 *   3. /api/music/list、state 查询 SD 卡曲目和播放状态；
 *   4. /api/music/play、pause、resume、seek、vol、mode 控制播放器。
 */
#include "music_web.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <components/system.h>
#include <components/log.h>
#include <components/netif.h>
#include <modules/wifi.h>
#include <modules/wifi_types.h>
#include <os/os.h>
#include "lwip/sockets.h"

#include "audio_player.h"
#include "web_page.h"

#define TAG "music_web"
#define AP_SSID     "bk7258_music"
#define AP_IP       "192.168.4.1"
#define AP_MASK     "255.255.255.0"
#define HTTP_PORT   80
#define JSON_SIZE   12288

static char s_req[2048];
static char s_hdr[256];
static char s_json[JSON_SIZE];

/*
 * 启动无密码 SoftAP 热点，固定 IP 192.168.4.1，供手机直连访问网页。
 * 副作用：配置 AP netif 地址并启动 WiFi AP。
 */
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
    ap.security = WIFI_SECURITY_NONE;
    ap.channel = 1;
    ap.max_con = 4;

    ret = bk_wifi_ap_set_config(&ap);
    if (ret == BK_OK)
        ret = bk_wifi_ap_start();
    if (ret == BK_OK)
        BK_LOGI(TAG, "softap started: ssid=%s ip=%s\r\n", AP_SSID, AP_IP);
    else
        BK_LOGE(TAG, "softap start failed, ret=%d\r\n", ret);
}

static void web_send_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        int n = send(fd, buf, len, 0);

        if (n <= 0)
            break;
        buf += n;
        len -= (size_t)n;
    }
}

/* 发送完整 HTTP 响应：先发响应头，再循环发送正文，避免大 JSON 被截断 */
static void web_send(int fd, int code, const char *type, const char *body, size_t len)
{
    int n = snprintf(s_hdr, sizeof(s_hdr),
                     "HTTP/1.1 %d OK\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %u\r\n"
                     "Cache-Control: no-store\r\n"
                     "Connection: close\r\n\r\n",
                     code, type, (unsigned int)len);

    if (n > 0)
        web_send_all(fd, s_hdr, (size_t)n);
    if (body && len > 0)
        web_send_all(fd, body, len);
}

static void web_send_text(int fd, int code, const char *text)
{
    web_send(fd, code, "text/plain; charset=utf-8", text, strlen(text));
}

static void trim_tail(char *s)
{
    size_t n = strlen(s);

    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}

static int hex_val(char c, uint8_t *val)
{
    if (c >= '0' && c <= '9') {
        *val = (uint8_t)(c - '0');
        return 1;
    }
    if (c >= 'a' && c <= 'f') {
        *val = (uint8_t)(c - 'a' + 10);
        return 1;
    }
    if (c >= 'A' && c <= 'F') {
        *val = (uint8_t)(c - 'A' + 10);
        return 1;
    }
    return 0;
}

static void url_decode(char *dst, size_t dst_size, const char *src)
{
    size_t i = 0;

    while (*src && i + 1 < dst_size) {
        if (*src == '%' && src[1] && src[2]) {
            uint8_t hi, lo;

            if (hex_val(src[1], &hi) && hex_val(src[2], &lo)) {
                dst[i++] = (char)((hi << 4) | lo);
                src += 3;
                continue;
            }
        }
        dst[i++] = (*src == '+') ? ' ' : *src;
        src++;
    }
    dst[i] = '\0';
}

static int form_get(const char *body, const char *key, char *out, size_t out_size)
{
    size_t klen = strlen(key);
    const char *p = body;

    if (!body || !key || !out || out_size == 0)
        return 0;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *val = p + klen + 1;
            const char *end = strchr(val, '&');
            size_t len = end ? (size_t)(end - val) : strlen(val);
            char tmp[512];

            if (len >= sizeof(tmp))
                len = sizeof(tmp) - 1;
            memcpy(tmp, val, len);
            tmp[len] = '\0';
            url_decode(out, out_size, tmp);
            return 1;
        }
        p = strchr(p, '&');
        if (!p)
            break;
        p++;
    }
    return 0;
}

/*
 * 处理单个 HTTP 连接：解析请求行、Content-Length 和表单 body，
 * 按路径分发到页面、曲目列表、状态查询或播放控制接口。
 * 副作用：阻塞当前网页任务直到响应发送完成。
 */
static void web_handle_client(int fd)
{
    struct timeval tv = {2, 0};
    int total;
    int header_end;
    int content_len = 0;
    char method[8] = {0};
    char path[512] = {0};
    char *cl;
    char *body;
    size_t body_len;

    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    total = recv(fd, s_req, sizeof(s_req) - 1, 0);
    if (total <= 0)
        return;
    s_req[total] = '\0';

    char *end = strstr(s_req, "\r\n\r\n");
    if (!end) {
        web_send(fd, 400, "text/plain", "bad request", 11);
        return;
    }
    header_end = (int)(end - s_req) + 4;
    cl = strstr(s_req, "Content-Length:");
    if (cl)
        content_len = atoi(cl + 15);
    if (content_len < 0)
        content_len = 0;
    if (content_len > (int)sizeof(s_req) - 1)
        content_len = (int)sizeof(s_req) - 1;

    while (total - header_end < content_len && total < (int)sizeof(s_req) - 1) {
        int n = recv(fd, s_req + total, (size_t)(sizeof(s_req) - 1 - total), 0);

        if (n <= 0)
            break;
        total += n;
        s_req[total] = '\0';
    }

    sscanf(s_req, "%7s %511s", method, path);
    *end = '\0';
    body = s_req + header_end;
    body_len = (total > header_end) ? (size_t)(total - header_end) : 0;
    body[body_len] = '\0';

    if (strcmp(method, "GET") == 0 &&
        (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)) {
        web_send(fd, 200, "text/html; charset=utf-8", s_web_html, strlen(s_web_html));
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/music/list") == 0) {
        int n = audio_player_list_json(s_json, sizeof(s_json));
        if (n >= 0)
            web_send(fd, 200, "application/json; charset=utf-8", s_json, (size_t)n);
        else
            web_send_text(fd, 500, "ERR: list failed");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/music/state") == 0) {
        int n = audio_player_state_json(s_json, sizeof(s_json));
        if (n >= 0)
            web_send(fd, 200, "application/json; charset=utf-8", s_json, (size_t)n);
        else
            web_send_text(fd, 500, "ERR: state failed");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/play") == 0) {
        char file[256];
        trim_tail(body);
        if (!form_get(body, "file", file, sizeof(file)) || file[0] == '\0')
            web_send_text(fd, 400, "ERR: missing file");
        else if (audio_player_play_file(file))
            web_send_text(fd, 200, "OK");
        else
            web_send_text(fd, 404, "ERR: file not found");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/pause") == 0) {
        audio_player_pause();
        web_send_text(fd, 200, "OK");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/resume") == 0) {
        audio_player_resume();
        web_send_text(fd, 200, "OK");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/stop") == 0) {
        audio_player_stop();
        web_send_text(fd, 200, "OK");
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/seek") == 0) {
        char val[32];
        trim_tail(body);
        if (!form_get(body, "ratio", val, sizeof(val)))
            web_send_text(fd, 400, "ERR: missing ratio");
        else {
            float ratio = strtof(val, NULL);
            if (ratio < 0)
                ratio = 0;
            if (ratio > 1)
                ratio = 1;
            audio_player_seek((uint32_t)(ratio * 100.0f + 0.5f));
            web_send_text(fd, 200, "OK");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/vol") == 0) {
        char val[32];
        trim_tail(body);
        if (!form_get(body, "level", val, sizeof(val)))
            web_send_text(fd, 400, "ERR: missing level");
        else {
            int level = atoi(val);
            if (level < 0)
                level = 0;
            if (level > 100)
                level = 100;
            audio_player_set_volume((uint8_t)level);
            web_send_text(fd, 200, "OK");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/music/mode") == 0) {
        char val[32];
        trim_tail(body);
        if (!form_get(body, "mode", val, sizeof(val)))
            web_send_text(fd, 400, "ERR: missing mode");
        else {
            uint8_t mode = 0;
            if (strcmp(val, "single") == 0)
                mode = 1;
            else if (strcmp(val, "shuffle") == 0)
                mode = 2;
            audio_player_set_mode(mode);
            web_send_text(fd, 200, "OK");
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/favicon.ico") == 0) {
        web_send(fd, 204, "text/plain", "", 0);
    } else {
        web_send(fd, 404, "text/plain", "not found", 9);
    }
}

static void web_server_task(void *arg)
{
    struct sockaddr_in addr;
    int srv;
    int opt = 1;

    (void)arg;
    srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        BK_LOGE(TAG, "socket failed\r\n");
        return;
    }
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(HTTP_PORT);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(srv, 4) != 0) {
        BK_LOGE(TAG, "http bind/listen failed\r\n");
        close(srv);
        return;
    }

    BK_LOGI(TAG, "http server ready: http://%s/\r\n", AP_IP);
    while (1) {
        int fd = accept(srv, NULL, NULL);

        if (fd < 0) {
            rtos_delay_milliseconds(20);
            continue;
        }
        web_handle_client(fd);
        close(fd);
    }
}

void music_web_init(void)
{
    bk_err_t ret;

    start_ap();
    ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "music_web",
                                   web_server_task, 6144, NULL);
    if (ret != BK_OK)
        BK_LOGE(TAG, "create web task failed, ret=%d\r\n", ret);
}
