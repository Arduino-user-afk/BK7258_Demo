/*
 * Online_ASR 网络层实现。
 *
 * 负责：
 *   1. WiFi STA 配置、启动和 DHCP IP 等待；
 *   2. TCP 连接及带超时的发送/接收；
 *   3. 按 FunASR 方案一构造 multipart 请求，边回调采集 PCM 边发送；
 *   4. 解析返回 JSON 中的 text 字段。
 *
 * 音频采集和 I2S 维持逻辑留在 ap_main.c，通过 asr_pcm_read_fn 回调注入。
 */
#include "asr_net.h"

#include <components/system.h>
#include <components/log.h>
#include <components/netif.h>
#include <modules/wifi.h>
#include <modules/wifi_types.h>
#include <os/os.h>

#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <errno.h>
#include <sys/time.h>
#include "lwip/sockets.h"

#define TAG                 "ASR_NET"

#define BOUNDARY            "----FunASRMcpBoundary7MA4YWxkTrZu0gW"// 与 FunASR 方案一一致，用于 multipart 请求分隔符
#define ASR_MODEL           "sensevoice"   // 服务端模型：sensevoice 或 paraformer
#define WAV_HEADER_LEN      44
#define TCP_TIMEOUT_SEC     10        // 长音频推理可能需要更久，收发超时 10s
#define NET_CHUNK_MAX       512       // 网络层单次 PCM 缓冲上限，单位采样
#define WIFI_WAIT_MS        20000     // 等待 DHCP 获取 IP 的最长时间 20s

/* 静态缓冲放在 BSS，避免主任务 4096 字节栈溢出 */
static uint8_t s_wav_hdr[WAV_HEADER_LEN];
static char s_prefix[768];
static char s_tail[96];
static char s_http_hdr[384];
static char s_resp[4096];
static int16_t s_chunk[NET_CHUNK_MAX];
static int s_stream_sock = -1;        // 当前流式上传 socket，-1 表示未打开

static void put_le16(uint8_t *p, uint16_t val)
{
    p[0] = (uint8_t)(val & 0xFFU);
    p[1] = (uint8_t)((val >> 8) & 0xFFU);
}

static void put_le32(uint8_t *p, uint32_t val)
{
    p[0] = (uint8_t)(val & 0xFFU);
    p[1] = (uint8_t)((val >> 8) & 0xFFU);
    p[2] = (uint8_t)((val >> 16) & 0xFFU);
    p[3] = (uint8_t)((val >> 24) & 0xFFU);
}

/* 生成 44 字节标准 16bit/单声道 PCM WAV 头，riff_size/data_size 由调用者指定 */
static void make_wav_header_sizes(uint8_t hdr[WAV_HEADER_LEN], uint32_t sample_rate,
                                  uint32_t riff_size, uint32_t data_size)
{
    memcpy(hdr + 0, "RIFF", 4);
    put_le32(hdr + 4, riff_size);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    put_le32(hdr + 16, 16);
    put_le16(hdr + 20, 1);                    // PCM 编码
    put_le16(hdr + 22, 1);                    // 单声道
    put_le32(hdr + 24, sample_rate);          // 采样率
    put_le32(hdr + 28, sample_rate * 2);      // 字节率 = 采样率 * 单声道 * 2 字节
    put_le16(hdr + 32, 2);                    // 块对齐
    put_le16(hdr + 34, 16);                   // 位深 16bit
    memcpy(hdr + 36, "data", 4);
    put_le32(hdr + 40, data_size);
}

/* 固定长度上传：WAV 头写入准确的数据长度 */
static void make_wav_header(uint8_t hdr[WAV_HEADER_LEN], uint32_t sample_rate, uint32_t pcm_bytes)
{
    make_wav_header_sizes(hdr, sample_rate, 36U + pcm_bytes, pcm_bytes);
}

/* 流式上传：整句长度事先未知，写最大值，服务端会按实际收到的数据解析 */
static void make_stream_wav_header(uint8_t hdr[WAV_HEADER_LEN], uint32_t sample_rate)
{
    make_wav_header_sizes(hdr, sample_rate, 0x7FFFFFFFU, 0x7FFFFFFFU);
}

/* 判断 STA 是否已经通过 DHCP 获取到非 0.0.0.0 的 IP */
static bool wifi_has_ip(void)
{
    netif_ip4_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    if (bk_netif_get_ip4_config(NETIF_IF_STA, &cfg) != BK_OK)
        return false;
    return cfg.ip[0] != '\0' && strcmp(cfg.ip, "0.0.0.0") != 0;
}

bk_err_t asr_net_wifi_connect(const char *ssid, const char *password)
{
    wifi_sta_config_t sta = WIFI_DEFAULT_STA_CONFIG();
    netif_ip4_config_t ip_cfg;
    bk_err_t ret;

    if (!ssid || !password)
        return BK_FAIL;

    memset(sta.ssid, 0, sizeof(sta.ssid));
    memset(sta.password, 0, sizeof(sta.password));
    strncpy(sta.ssid, ssid, sizeof(sta.ssid) - 1);
    strncpy(sta.password, password, sizeof(sta.password) - 1);

    ret = bk_wifi_sta_set_config(&sta);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "wifi set config failed, ret=%d\r\n", ret);
        return ret;
    }

    ret = bk_wifi_sta_start();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "wifi sta start failed, ret=%d\r\n", ret);
        return ret;
    }

    for (uint16_t waited = 0; waited < WIFI_WAIT_MS; waited += 500) {
        if (wifi_has_ip()) {
            memset(&ip_cfg, 0, sizeof(ip_cfg));
            if (bk_netif_get_ip4_config(NETIF_IF_STA, &ip_cfg) == BK_OK)
                BK_LOGI(TAG, "WiFi connected, IP=%s\r\n", ip_cfg.ip);
            return BK_OK;
        }
        rtos_delay_milliseconds(500);   // 每 500ms 查询一次 DHCP 状态
    }

    BK_LOGW(TAG, "WiFi get IP timeout\r\n");
    bk_wifi_sta_stop();
    return BK_FAIL;
}

/* 循环发送直到 len 字节全部写入 TCP 发送缓冲；失败返回 BK_FAIL */
static bk_err_t tcp_send_all(int sock, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;

    while (len > 0) {
        int n = send(sock, p, len, 0);

        if (n <= 0) {
            BK_LOGE(TAG, "tcp send failed, ret=%d, errno=%d\r\n", n, errno);
            return BK_FAIL;
        }
        p += n;
        len -= (size_t)n;
    }
    return BK_OK;
}

/* 建立到 FunASR 服务器的 TCP 连接，设置 5s 收发超时；失败返回 -1 */
static int tcp_connect_server(const char *server_ip, uint16_t port)
{
    struct sockaddr_in addr;
    struct timeval tv = {TCP_TIMEOUT_SEC, 0};
    int sock = socket(AF_INET, SOCK_STREAM, 0);

    if (sock < 0) {
        BK_LOGE(TAG, "socket create failed, errno=%d\r\n", errno);
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, server_ip, &addr.sin_addr) != 1) {
        BK_LOGE(TAG, "invalid server ip: %s\r\n", server_ip);
        close(sock);
        return -1;
    }

    if (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        BK_LOGE(TAG, "tcp connect failed, errno=%d\r\n", errno);
        close(sock);
        return -1;
    }

    // 服务器异常时 recv 最多阻塞 5s，避免卡死主循环
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return sock;
}

/* 从 JSON 中提取 "text":"..." 内容，保留 UTF-8 中文，简单跳过反斜杠转义 */
static void extract_json_text(const char *json, char *out, size_t out_sz)
{
    const char *key = "\"text\":\"";
    const char *s = strstr(json, key);
    size_t n = 0;

    if (!out || out_sz == 0)
        return;

    if (!s) {
        out[0] = '\0';
        return;
    }

    s += strlen(key);
    while (*s && *s != '"' && n + 1 < out_sz) {
        if (*s == '\\' && s[1])
            s++;
        out[n++] = *s++;
    }
    out[n] = '\0';
}

bk_err_t asr_net_recognize(const char *server_ip, uint16_t port,
                           uint32_t sample_rate, uint32_t pcm_bytes,
                           uint32_t chunk_samples,
                           asr_pcm_read_fn read_pcm,
                           char *text, size_t text_size)
{
    uint32_t sent = 0;
    uint32_t resp_len = 0;
    int sock;
    int plen, tlen, hlen;
    size_t content_len;
    bk_err_t ret;

    if (!server_ip || !read_pcm || !text || text_size == 0 ||
        chunk_samples == 0 || chunk_samples > NET_CHUNK_MAX) {
        return BK_FAIL;
    }

    text[0] = '\0';

    sock = tcp_connect_server(server_ip, port);
    if (sock < 0)
        return BK_FAIL;

    plen = snprintf(s_prefix, sizeof(s_prefix),
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"model\"\r\n\r\n"
        ASR_MODEL "\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"language\"\r\n\r\n"
        "zh\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"response_format\"\r\n\r\n"
        "json\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"file\"; filename=\"mic.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\n",
        BOUNDARY, BOUNDARY, BOUNDARY, BOUNDARY);
    tlen = snprintf(s_tail, sizeof(s_tail), "\r\n--%s--\r\n", BOUNDARY);
    if (plen <= 0 || (size_t)plen >= sizeof(s_prefix) ||
        tlen <= 0 || (size_t)tlen >= sizeof(s_tail)) {
        BK_LOGE(TAG, "multipart format buffer overflow\r\n");
        ret = BK_FAIL;
        goto exit;
    }

    make_wav_header(s_wav_hdr, sample_rate, pcm_bytes);
    content_len = (size_t)plen + WAV_HEADER_LEN + pcm_bytes + (size_t)tlen;
    hlen = snprintf(s_http_hdr, sizeof(s_http_hdr),
        "POST /v1/audio/transcriptions HTTP/1.1\r\n"
        "Host: %s:%u\r\n"
        "Content-Type: multipart/form-data; boundary=%s\r\n"
        "Content-Length: %u\r\n"
        "Connection: close\r\n\r\n",
        server_ip, (unsigned int)port, BOUNDARY, (unsigned int)content_len);
    if (hlen <= 0 || (size_t)hlen >= sizeof(s_http_hdr)) {
        BK_LOGE(TAG, "http header buffer overflow\r\n");
        ret = BK_FAIL;
        goto exit;
    }

    // 先发 HTTP 头、multipart 前缀和 44 字节 WAV 头，后面边采边发 PCM
    if (tcp_send_all(sock, s_http_hdr, (size_t)hlen) != BK_OK ||
        tcp_send_all(sock, s_prefix, (size_t)plen) != BK_OK ||
        tcp_send_all(sock, s_wav_hdr, WAV_HEADER_LEN) != BK_OK) {
        ret = BK_FAIL;
        goto exit;
    }

    while (sent < pcm_bytes) {
        uint32_t want_samples = chunk_samples;
        uint32_t want_bytes;

        // 最后一块不足整块时按剩余字节数缩减采样数
        if ((pcm_bytes - sent) < chunk_samples * sizeof(int16_t))
            want_samples = (pcm_bytes - sent) / sizeof(int16_t);
        want_bytes = want_samples * sizeof(int16_t);
        if (want_samples == 0)
            break;

        ret = read_pcm(s_chunk, want_samples);
        if (ret != BK_OK) {
            BK_LOGE(TAG, "pcm read failed, ret=%d\r\n", ret);
            goto exit;
        }

        if (tcp_send_all(sock, s_chunk, want_bytes) != BK_OK) {
            ret = BK_FAIL;
            goto exit;
        }
        sent += want_bytes;
    }

    if (tcp_send_all(sock, s_tail, (size_t)tlen) != BK_OK) {
        ret = BK_FAIL;
        goto exit;
    }

    // 读取 HTTP 响应，服务器带 Connection: close，读完后对端关闭连接
    while (resp_len + 1 < sizeof(s_resp)) {
        int n = recv(sock, s_resp + resp_len, sizeof(s_resp) - 1 - resp_len, 0);

        if (n <= 0)
            break;
        resp_len += (uint32_t)n;
    }
    s_resp[resp_len] = '\0';

    {
        char *body = strstr(s_resp, "\r\n\r\n");
        if (body) {
            body += 4;
            extract_json_text(body, text, text_size);
            ret = BK_OK;
        } else {
            BK_LOGE(TAG, "bad response: %s\r\n", s_resp);
            ret = BK_FAIL;
        }
    }

exit:
    close(sock);
    return ret;
}

/* 发送一个 HTTP chunked 数据块：十六进制长度\r\n + 数据 + \r\n */
static bk_err_t tcp_send_chunk(int sock, const void *buf, size_t len)
{
    char hdr[16];
    int n;

    if (len == 0)
        return BK_OK;

    n = snprintf(hdr, sizeof(hdr), "%x\r\n", (unsigned int)len);
    if (n <= 0 || (size_t)n >= sizeof(hdr))
        return BK_FAIL;

    if (tcp_send_all(sock, hdr, (size_t)n) != BK_OK)
        return BK_FAIL;
    if (tcp_send_all(sock, buf, len) != BK_OK)
        return BK_FAIL;
    return tcp_send_all(sock, "\r\n", 2);
}

/* 组装 multipart 前缀和结束边界，供固定长度与流式上传共用 */
static bk_err_t build_multipart(void)
{
    int plen = snprintf(s_prefix, sizeof(s_prefix),
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"model\"\r\n\r\n"
        ASR_MODEL "\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"language\"\r\n\r\n"
        "zh\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"response_format\"\r\n\r\n"
        "json\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"file\"; filename=\"mic.wav\"\r\n"
        "Content-Type: audio/wav\r\n\r\n",
        BOUNDARY, BOUNDARY, BOUNDARY, BOUNDARY);
    int tlen = snprintf(s_tail, sizeof(s_tail), "\r\n--%s--\r\n", BOUNDARY);

    if (plen <= 0 || (size_t)plen >= sizeof(s_prefix) ||
        tlen <= 0 || (size_t)tlen >= sizeof(s_tail))
        return BK_FAIL;

    return BK_OK;
}

/* 读取 HTTP 响应并提取 JSON text 字段，成功后关闭 sock */
static bk_err_t read_response_text(int sock, char *text, size_t text_size)
{
    uint32_t resp_len = 0;
    char *body;

    text[0] = '\0';
    while (resp_len + 1 < sizeof(s_resp)) {
        int n = recv(sock, s_resp + resp_len, sizeof(s_resp) - 1 - resp_len, 0);

        if (n <= 0)
            break;
        resp_len += (uint32_t)n;
    }
    s_resp[resp_len] = '\0';

    body = strstr(s_resp, "\r\n\r\n");
    if (!body) {
        BK_LOGE(TAG, "bad response: %s\r\n", s_resp);
        return BK_FAIL;
    }

    body += 4;
    extract_json_text(body, text, text_size);
    return BK_OK;
}

bk_err_t asr_net_stream_begin(const char *server_ip, uint16_t port, uint32_t sample_rate)
{
    int hlen;
    int sock;

    if (!server_ip || s_stream_sock >= 0)
        return BK_FAIL;

    if (build_multipart() != BK_OK) {
        BK_LOGE(TAG, "multipart format buffer overflow\r\n");
        return BK_FAIL;
    }

    sock = tcp_connect_server(server_ip, port);
    if (sock < 0)
        return BK_FAIL;

    make_stream_wav_header(s_wav_hdr, sample_rate);
    hlen = snprintf(s_http_hdr, sizeof(s_http_hdr),
        "POST /v1/audio/transcriptions HTTP/1.1\r\n"
        "Host: %s:%u\r\n"
        "Content-Type: multipart/form-data; boundary=%s\r\n"
        "Transfer-Encoding: chunked\r\n"
        "Connection: close\r\n\r\n",
        server_ip, (unsigned int)port, BOUNDARY);
    if (hlen <= 0 || (size_t)hlen >= sizeof(s_http_hdr)) {
        BK_LOGE(TAG, "http header buffer overflow\r\n");
        close(sock);
        return BK_FAIL;
    }

    if (tcp_send_all(sock, s_http_hdr, (size_t)hlen) != BK_OK ||
        tcp_send_chunk(sock, s_prefix, strlen(s_prefix)) != BK_OK ||
        tcp_send_chunk(sock, s_wav_hdr, WAV_HEADER_LEN) != BK_OK) {
        close(sock);
        return BK_FAIL;
    }

    s_stream_sock = sock;
    return BK_OK;
}

bk_err_t asr_net_stream_write(const int16_t *pcm, uint32_t samples)
{
    if (!pcm || samples == 0 || s_stream_sock < 0)
        return BK_FAIL;

    if (tcp_send_chunk(s_stream_sock, pcm, samples * sizeof(int16_t)) != BK_OK) {
        asr_net_stream_abort();
        return BK_FAIL;
    }
    return BK_OK;
}

bk_err_t asr_net_stream_end(char *text, size_t text_size)
{
    int sock = s_stream_sock;
    bk_err_t ret;

    if (sock < 0 || !text || text_size == 0)
        return BK_FAIL;

    s_stream_sock = -1;
    text[0] = '\0';

    if (tcp_send_chunk(sock, s_tail, strlen(s_tail)) != BK_OK ||
        tcp_send_all(sock, "0\r\n\r\n", 5) != BK_OK) {
        close(sock);
        return BK_FAIL;
    }

    ret = read_response_text(sock, text, text_size);
    close(sock);
    return ret;
}

void asr_net_stream_abort(void)
{
    if (s_stream_sock >= 0) {
        close(s_stream_sock);
        s_stream_sock = -1;
    }
}
