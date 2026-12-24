/*
 * Web 文本输入测试：
 *   1. 启动 SoftAP 热点 bk7258_web，默认地址 192.168.4.1；
 *   2. 内置 HTTP 服务：GET / 返回输入页面，GET /api/cmd?text=xxx 接收文本；
 *   3. 收到的文本经串口打印，便于 MCU 后续接入语音识别或命令控制。
 */
#include "web_audio.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <components/system.h>
#include <components/log.h>
#include <components/netif.h>
#include <modules/wifi.h>
#include <modules/wifi_types.h>
#include <os/os.h>
#include "lwip/sockets.h"

#include "web_page.h"

#define TAG "web_audio"

static const char *s_ap_ssid = "bk7258_web";
static const char *s_ap_ip = "192.168.4.1";
static const uint16_t s_http_port = 80;

/* 十六进制字符转数值，成功返回 1，失败返回 0 */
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

/* 解码 URL 查询参数：%XX 转为原始字节，+ 转为空格 */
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

static void send_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        int n = send(fd, buf, len, 0);

        if (n <= 0)
            break;
        buf += n;
        len -= (size_t)n;
    }
}

/* 发送 HTTP 响应；Connection: close 让每次请求结束后客户端重新建连 */
static void send_resp(int fd, int code, const char *type, const char *body, size_t len)
{
    char hdr[160];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d OK\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %u\r\n"
                     "Cache-Control: no-store\r\n"
                     "Connection: close\r\n\r\n",
                     code, type, (unsigned int)len);

    if (n > 0)
        send_all(fd, hdr, (size_t)n);
    if (body && len > 0)
        send_all(fd, body, len);
}

static void send_text(int fd, int code, const char *text)
{
    send_resp(fd, code, "text/plain; charset=utf-8", text, strlen(text));
}

static void handle_client(int fd)
{
    char req[1024];
    char method[8] = {0};
    char path[512] = {0};
    char text[256] = {0};
    struct timeval tv = {2, 0};
    char *query;
    char *amp;
    int n;

    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    n = recv(fd, req, sizeof(req) - 1, 0);
    if (n <= 0)
        return;
    req[n] = '\0';

    if (sscanf(req, "%7s %511s", method, path) != 2) {
        send_text(fd, 400, "bad request");
        return;
    }

    if (strcmp(method, "GET") == 0 &&
        (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)) {
        send_resp(fd, 200, "text/html; charset=utf-8", s_index_html, strlen(s_index_html));
        return;
    }

    if (strcmp(method, "GET") == 0 && strncmp(path, "/api/cmd", 8) == 0) {
        query = strchr(path, '?');
        if (!query || strncmp(query + 1, "text=", 5) != 0) {
            send_text(fd, 400, "missing text");
            return;
        }

        // 页面只用 text 一个参数，遇到 & 截断，避免把后续参数拼进文本
        amp = strchr(query + 1, '&');
        if (amp)
            *amp = '\0';
        url_decode(text, sizeof(text), query + 6);

        if (text[0] == '\0') {
            send_text(fd, 400, "empty text");
            return;
        }

        // 串口打印网页发来的完整语句，UTF-8 原样输出
        BK_LOGI(TAG, "recv text: %s\r\n", text);
        send_text(fd, 200, "OK");
        return;
    }

    send_text(fd, 404, "not found");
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
    addr.sin_port = htons(s_http_port);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(srv, 4) != 0) {
        BK_LOGE(TAG, "http bind/listen failed\r\n");
        close(srv);
        return;
    }

    BK_LOGI(TAG, "http server ready: http://%s/\r\n", s_ap_ip);
    while (1) {
        int fd = accept(srv, NULL, NULL);

        if (fd < 0) {
            rtos_delay_milliseconds(20);   // 无连接时让出 CPU 20ms
            continue;
        }
        handle_client(fd);
        close(fd);
    }
}

static void web_ap_start(void)
{
    wifi_ap_config_t ap = WIFI_DEFAULT_AP_CONFIG();
    netif_ip4_config_t ip;
    bk_err_t ret;

    memset(&ip, 0, sizeof(ip));
    snprintf(ip.ip, sizeof(ip.ip), "%s", s_ap_ip);
    snprintf(ip.mask, sizeof(ip.mask), "255.255.255.0");
    snprintf(ip.gateway, sizeof(ip.gateway), "%s", s_ap_ip);
    snprintf(ip.dns, sizeof(ip.dns), "%s", s_ap_ip);
    ret = bk_netif_set_ip4_config(NETIF_IF_AP, &ip);
    if (ret != BK_OK)
        BK_LOGE(TAG, "set ap ip failed, ret=%d\r\n", ret);

    memset(ap.ssid, 0, sizeof(ap.ssid));
    memset(ap.password, 0, sizeof(ap.password));
    strncpy(ap.ssid, s_ap_ssid, sizeof(ap.ssid) - 1);
    ap.security = WIFI_SECURITY_NONE;   // 测试热点不设密码
    ap.channel = 1;
    ap.max_con = 4;

    ret = bk_wifi_ap_set_config(&ap);
    if (ret == BK_OK)
        ret = bk_wifi_ap_start();
    if (ret == BK_OK)
        BK_LOGI(TAG, "softap started: ssid=%s ip=%s\r\n", s_ap_ssid, s_ap_ip);
    else
        BK_LOGE(TAG, "softap start failed, ret=%d\r\n", ret);
}

void web_audio_start(void)
{
    bk_err_t ret;

    web_ap_start();

    // HTTP 服务放 CPU1，避免阻塞 CPU0 的系统任务
    ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "web_srv",
                                   web_server_task, 6144, NULL);
    if (ret != BK_OK)
        BK_LOGE(TAG, "create web task failed, ret=%d\r\n", ret);
}
