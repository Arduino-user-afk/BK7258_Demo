# 单片机音频采集并上传 FunASR API 指南

> 服务端：`d:\Github_Resources\FunASR-main` 的 `funasr-server`（SenseVoice，OpenAI 兼容接口）
> 服务地址（电脑本机）：`http://localhost:8000`
> 单片机/局域网设备访问：把 `localhost` 换成运行 FunASR 电脑的局域网 IP，获取方法见第二节。
> 适用：BK7258 / ESP32 等带 WiFi + 麦克风的 MCU

---

## 一、先说清楚：是否支持“流式上传/流式识别”？

**当前接口不是真正的流式识别接口，也不是只能流式上传：**

| 项目 | 现状 |
|---|---|
| 接口形式 | 普通 HTTP POST，一次提交**一整段音频** |
| 返回方式 | 上传完成后一次性返回 JSON（`{"text":"前进"}`） |
| 是否支持 WebSocket / 边说边返回中间文字 | **不支持** |
| 上传 `multipart/form-data` 文件 | 支持（`POST /v1/audio/transcriptions`） |
| 上传 base64 文本 JSON | 支持（`POST /v1/audio/transcriptions/json`） |
| 请求体边采集边发送（HTTP 流式写入） | **可以**：只要提前算好 `Content-Length`，MCU 可以一边采集 PCM 一边通过 socket 发送，不需要整段音频先存内存 |
| 分段上传模拟实时 | 可以：每 1 秒切一段 WAV 单独请求，循环上传 |

> 结论：最实用的是 **固定时长（推荐 2 秒）录音 + 边采边发 multipart 请求**。服务器收完 2 秒音频后推理并返回 JSON（CPU 上通常几百毫秒）。如果必须“实时返回中间结果”，需要后续在服务端新增 WebSocket/分块流式接口。

---

## 二、服务地址与接口

### 1. localhost 和局域网 IP 的区别

`localhost` 永远指向“当前这台设备自己”（127.0.0.1），所以：

| 访问方 | 应该使用的地址 | 说明 |
| --- | --- | --- |
| 运行 FunASR 的电脑本机（浏览器、curl、PC 脚本） | `http://localhost:8000` | 只在本机有效，方便本机测试 |
| 同一局域网的单片机、手机、其他电脑 | `http://<电脑局域网IP>:8000` | 必须填电脑在当前 Wi-Fi/以太网中的实际 IP，例如 `http://192.168.x.x:8000` |

> 单片机上的 `localhost` 指的是单片机自己，不是你的电脑，所以烧录到单片机时必须把 `SERVER_IP` 改成电脑的局域网 IP。文档示例默认用 `localhost`，实际使用时按下面方法查 IP 后替换。

另外要确认 FunASR 服务监听的是 `0.0.0.0:8000`（或至少监听电脑局域网网卡），而不是只监听 `127.0.0.1:8000`，否则只有电脑本机能访问，单片机会连接超时。

### 2. 如何获取运行 FunASR 电脑的局域网 IP

**Windows（最常用）：**

1. 打开命令提示符或 PowerShell，输入：

   ```powershell
   ipconfig
   ```

2. 找到当前正在联网的网卡（`无线局域网适配器 WLAN` 或 `以太网适配器`），查看其中的 **IPv4 地址 / IPv4 Address**，例如 `192.168.1.23`，这就是局域网 IP；同时看一下 **默认网关 / Default Gateway**，例如 `192.168.1.1`。
3. 如果电脑装了 VPN、WSL、VMware、Docker 等，会有多个网卡和多个 IPv4 地址，优先选“默认网关不为空、且和手机/路由器在同一网段”的那个地址。也可以用 PowerShell 直接筛选：

   ```powershell
   Get-NetIPConfiguration | Where-Object {$_.IPv4DefaultGateway -ne $null} |
       Select-Object InterfaceAlias, IPv4Address, IPv4DefaultGateway
   ```

   或查看默认路由对应的接口：

   ```powershell
   route print -4
   ```

4. 也可以登录路由器管理页面，在“已连接设备 / DHCP 客户端列表”中找到这台电脑名称对应的 IP。

**Linux / macOS：**

```sh
# Linux
ip -4 addr show
hostname -I

# macOS（Wi-Fi 网卡通常是 en0）
ipconfig getifaddr en0
```

**验证 IP 是否正确：**

- 在运行 FunASR 的电脑本机访问 `http://localhost:8000/health`，应返回 `{"status":"ok",...}`；
- 让手机或另一台电脑连同一个 Wi-Fi，访问 `http://<电脑局域网IP>:8000/health`，也能返回 `ok` 才说明局域网可达；
- 如果手机也打不开，检查 Windows 防火墙、路由器是否开启了“AP 隔离/访客网络隔离”、电脑是否连了 VPN。

**IP 会变化：**

- 家用路由器通常用 DHCP 分配 IP，电脑重启或过一段时间后 IP 可能改变；可以在路由器里给电脑绑定“静态 IP / DHCP 地址保留”，或者每次启动 FunASR 时重新用 `ipconfig` 查一次，只修改代码里的 `SERVER_IP` 一处。
- 局域网内其他设备访问不通时，在电脑上用管理员 PowerShell 放行端口：

```powershell
New-NetFirewallRule -DisplayName "FunASR API 8000" -Direction Inbound -Protocol TCP -LocalPort 8000 -Action Allow
```

### 3. 接口地址

- 端口：`8000`
- 本机健康检查：浏览器打开 `http://localhost:8000/health`，返回 `{"status":"ok",...}`
- 单片机/其他设备健康检查：`http://<电脑局域网IP>:8000/health`

### 接口 1：multipart 文件上传（**单片机推荐**）

```http
POST /v1/audio/transcriptions HTTP/1.1
Host: localhost:8000
Content-Type: multipart/form-data; boundary=----FunASRMcpBoundary7MA4YWxkTrZu0gW
Content-Length: <由单片机计算>

字段：
- file          音频文件，WAV 格式，filename="mic.wav"
- model         sensevoice
- language      zh
- response_format  json 或 verbose_json
```

### 接口 2：base64 文本 JSON 上传（浏览器/PC 方便，单片机不推荐）

```http
POST /v1/audio/transcriptions/json HTTP/1.1
Content-Type: application/json

{
  "file_base64": "<整个 wav 文件的 base64>",
  "filename": "mic.wav",
  "model": "sensevoice",
  "language": "zh",
  "response_format": "json"
}
```

> base64 会让体积增加约 33%，2 秒 WAV 变成约 85KB 字符串，且需要先缓存整段 WAV，MCU 上不划算；除非你的 SDK 只能方便地发文本 JSON，否则用接口 1。

### 返回 JSON

- `response_format=json`：`{"text":"前进"}`
- `response_format=verbose_json`：

```json
{
  "task": "transcribe",
  "language": "zh",
  "duration": 2.0,
  "text": "前进",
  "segments": [{"id": 0, "start": 0.0, "end": 2.0, "text": "前进", "words": []}]
}
```

无语音/静音时 `text` 为空字符串 `""`。

---

## 三、MCU 音频格式要求

| 项目 | 要求 |
|---|---|
| 采样率 | 16000 Hz |
| 位深 | 16-bit 有符号 PCM（little-endian） |
| 声道 | 单声道 |
| 文件格式 | WAV（44 字节标准头 + PCM 数据） |
| 时长 | 建议 1~5 秒，推荐 2 秒（越短推理越快） |
| 音量 | 正常音量说话，麦克风离嘴 10~30cm；太小声会识别为空或误识别 |
| 麦克风 | INMP441/ICS-43434 等 I2S 数字麦克风，或模拟麦 + ADC；配置为 16kHz、单声道、16bit |

2 秒音频大小：`16000 × 2 字节 × 2 秒 = 64000 字节 PCM`，加上 WAV 头 44 字节和多部分表单头尾，HTTP 请求体约 65KB。

---

## 四、方案一：单片机边采集边上传（推荐）

流程：

1. 连接 WiFi（与电脑在同一局域网）；
2. `TCP connect` 到 `SERVER_HOST:SERVER_PORT`（本机测试可用 `localhost:8000`，单片机必须填运行 FunASR 电脑的局域网 IP，获取方法见第二节）；
3. 计算固定大小的 `Content-Length`（字段前缀 + WAV 头 44 + PCM 总字节 + 结束边界）；
4. 依次发送：HTTP 请求头 → multipart 前缀 → 44 字节 WAV 头 → 循环采集 PCM（每次 20ms = 320 采样 = 640 字节）并 `send` → multipart 结束边界；
5. 读取 HTTP 响应，解析 JSON 中的 `text` 字段；
6. 关闭 socket，进入下一次录音（或按需阻塞循环）。

> 每次只占一块 640 字节 DMA/发送缓冲，不需要把 64KB 音频放进 RAM。

### 完整 C 代码（可直接改端口函数使用）

```c
/*
 * 单片机采集音频并上传 FunASR API（multipart 边采边传）
 * 音频：16 kHz / 16 bit 有符号 PCM / 单声道 / WAV
 * 默认录音 2 秒，每次采集 20ms（320 采样）发送一块
 * 平台：BK7258 / ESP32 等带 WiFi 与 I2S 麦克风的 MCU（需实现 mcu_* 移植函数）
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* ================= 配置 ================= */
#define WIFI_SSID         "你的WiFi名称"
#define WIFI_PASSWORD     "你的WiFi密码"
#define SERVER_IP         "localhost" /* 本机测试用 localhost；单片机必须改为运行 FunASR 电脑的局域网 IP，可用 ipconfig 查询 */
#define SERVER_PORT       8000

#define SAMPLE_RATE       16000
#define RECORD_MS         2000
#define PCM_BYTES         ((SAMPLE_RATE) * 2 * (RECORD_MS) / 1000) /* 64000 */
#define MIC_CHUNK_SAMPLES 320   /* 20ms 一块 */
#define BOUNDARY          "----FunASRMcpBoundary7MA4YWxkTrZu0gW"

/* ================= 需要移植的底层接口 ================= */
/* 返回值约定：0 成功，<0 失败 */
extern int  mcu_wifi_connect(const char *ssid, const char *password);
extern int  mcu_mic_init(int sample_rate);
extern int  mcu_mic_read(int16_t *buf, size_t samples); /* 阻塞读取 samples 个采样(16bit PCM) */

/* TCP socket 接口：socket 句柄或 0 起始均可，失败返回 <0 */
extern int  mcu_tcp_connect(const char *host, int port);
extern int  mcu_tcp_send_all(int sock, const void *buf, size_t len); /* 必须把 len 字节全部发完 */
extern int  mcu_tcp_recv(int sock, void *buf, size_t len, int timeout_ms); /* 返回字节数，0=连接关闭，<0=超时/错误 */
extern void mcu_tcp_close(int sock);

/* ================= WAV 头工具 ================= */
static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
    p[2] = (uint8_t)((v >> 16) & 0xff);
    p[3] = (uint8_t)((v >> 24) & 0xff);
}

static void make_wav_header(uint8_t hdr[44], uint32_t pcm_bytes)
{
    memcpy(hdr + 0,  "RIFF", 4);
    put_u32(hdr + 4,  36 + pcm_bytes);
    memcpy(hdr + 8,  "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    put_u32(hdr + 16, 16);              /* fmt 块大小 */
    put_u16(hdr + 20, 1);               /* PCM 编码 */
    put_u16(hdr + 22, 1);               /* 单声道 */
    put_u32(hdr + 24, SAMPLE_RATE);     /* 采样率 */
    put_u32(hdr + 28, SAMPLE_RATE * 2); /* 字节率 = 采样率 * 声道 * 2 */
    put_u16(hdr + 32, 2);               /* 块对齐 */
    put_u16(hdr + 34, 16);              /* 位深 */
    memcpy(hdr + 36, "data", 4);
    put_u32(hdr + 40, pcm_bytes);       /* PCM 数据长度 */
}

/* 从 JSON 中粗略提取 "text":"..."（UTF-8 原样输出，简单处理反斜杠转义） */
static int extract_json_text(const char *json, char *out, size_t out_sz)
{
    const char *key = "\"text\":\"";
    const char *s = strstr(json, key);
    size_t n = 0;
    if (!s) {
        if (out_sz) out[0] = '\0';
        return 0;
    }
    s += strlen(key);
    while (*s && *s != '"' && n + 1 < out_sz) {
        if (*s == '\\' && s[1]) { /* 跳过转义反斜杠，保留后一个字符 */
            ++s;
        }
        out[n++] = *s++;
    }
    out[n] = '\0';
    return (int)n;
}

/* ================= 核心流程 ================= */
int funasr_record_and_upload(void)
{
    int rc = -1;
    int sock = -1;
    int16_t mic_buf[MIC_CHUNK_SAMPLES];
    uint8_t wav_hdr[44];
    char prefix[1024];
    char tail[128];
    char http_hdr[512];
    char resp[2048];
    size_t resp_len = 0;

    const size_t pcm_bytes = (size_t)PCM_BYTES;

    if (mcu_wifi_connect(WIFI_SSID, WIFI_PASSWORD) != 0) return -1;
    if (mcu_mic_init(SAMPLE_RATE) != 0) return -2;

    sock = mcu_tcp_connect(SERVER_IP, SERVER_PORT);
    if (sock < 0) return -3;

    /* 1) 构造 multipart 前缀 */
    int plen = snprintf(prefix, sizeof(prefix),
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"model\"\r\n\r\n"
        "sensevoice\r\n"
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
    if (plen <= 0 || (size_t)plen >= sizeof(prefix)) {
        mcu_tcp_close(sock);
        return -4;
    }

    /* 2) 结束边界和 WAV 头 */
    int tlen = snprintf(tail, sizeof(tail), "\r\n--%s--\r\n", BOUNDARY);
    if (tlen <= 0 || (size_t)tlen >= sizeof(tail)) {
        mcu_tcp_close(sock);
        return -4;
    }
    make_wav_header(wav_hdr, (uint32_t)pcm_bytes);

    /* 3) 计算 Content-Length（必须与实际发送字节数完全一致） */
    size_t content_len = (size_t)plen + sizeof(wav_hdr) + pcm_bytes + (size_t)tlen;

    int hlen = snprintf(http_hdr, sizeof(http_hdr),
        "POST /v1/audio/transcriptions HTTP/1.1\r\n"
        "Host: %s:%d\r\n"
        "Content-Type: multipart/form-data; boundary=%s\r\n"
        "Content-Length: %u\r\n"
        "Connection: close\r\n\r\n",
        SERVER_IP, SERVER_PORT, BOUNDARY, (unsigned)content_len);
    if (hlen <= 0 || (size_t)hlen >= sizeof(http_hdr)) {
        mcu_tcp_close(sock);
        return -4;
    }

    /* 4) 发送 HTTP 头、multipart 前缀、WAV 头 */
    if (mcu_tcp_send_all(sock, http_hdr, (size_t)hlen) < 0 ||
        mcu_tcp_send_all(sock, prefix,   (size_t)plen) < 0 ||
        mcu_tcp_send_all(sock, wav_hdr,  sizeof(wav_hdr)) < 0) {
        rc = -5;
        goto cleanup;
    }

    /* 5) 边采集边发送 PCM：每次 20ms（320 采样 = 640 字节） */
    size_t sent = 0;
    while (sent < pcm_bytes) {
        size_t want = MIC_CHUNK_SAMPLES;
        if (want * 2 > pcm_bytes - sent) want = (pcm_bytes - sent) / 2;
        if (mcu_mic_read(mic_buf, want) != 0) { rc = -6; goto cleanup; }
        size_t bytes = want * 2;
        if (mcu_tcp_send_all(sock, mic_buf, bytes) < 0) { rc = -7; goto cleanup; }
        sent += bytes;
    }

    /* 6) 发送 multipart 结束边界 */
    if (mcu_tcp_send_all(sock, tail, (size_t)tlen) < 0) { rc = -8; goto cleanup; }

    /* 7) 读取 HTTP 响应 */
    while (resp_len + 1 < sizeof(resp)) {
        int n = mcu_tcp_recv(sock, resp + resp_len, sizeof(resp) - 1 - resp_len, 5000);
        if (n <= 0) break;
        resp_len += (size_t)n;
    }
    resp[resp_len] = '\0';

    /* 8) 提取 JSON 里的 text 字段并打印（串口按 UTF-8 显示） */
    {
        char *body = strstr(resp, "\r\n\r\n");
        if (body) {
            char text[160] = {0};
            body += 4;
            extract_json_text(body, text, sizeof(text));
            printf("FunASR text: %s\r\n", text);
            rc = 0;
        } else {
            printf("bad response:\r\n%s\r\n", resp);
            rc = -9;
        }
    }

cleanup:
    mcu_tcp_close(sock);
    return rc;
}
```

### 移植实现参考

**1) 网络层（lwIP / BSD socket，BK7258 与 ESP-IDF 通常都可用）**

```c
#include <sys/socket.h>
#include <netdb.h>
#include <sys/time.h>

int mcu_tcp_connect(const char *host, int port)
{
    struct sockaddr_in addr;
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return -1;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        close(sock);
        return -1;
    }
    if (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(sock);
        return -1;
    }
    return sock;
}

int mcu_tcp_send_all(int sock, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        int n = send(sock, p, len, 0);
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

int mcu_tcp_recv(int sock, void *buf, size_t len, int timeout_ms)
{
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return recv(sock, buf, len, 0); /* 0=对端关闭，<0=超时/错误 */
}

void mcu_tcp_close(int sock) { close(sock); }
```

**2) 麦克风采集层（按 SDK 填写）**

- I2S 数字麦（INMP441 等）：初始化 I2S 为 16kHz、16bit、单声道（只取左声道或右声道），`mcu_mic_read()` 里调用 SDK 的 I2S DMA 读取函数，阻塞等到 `samples` 个 int16 采样后返回 0；
- 模拟麦：ADC 采样 → 软件降采样到 16kHz → 转 16bit PCM 放入 `buf`；
- 注意 MCU 侧声道选择与字节序（WAV 要求 little-endian，Cortex-M 本身就是小端）；
- WiFi 连接、`mcu_wifi_connect` 用 BK7258 SDK 的 STA 连接示例或 ESP-IDF `esp_wifi_*` 实现。

**3) BK7258 提示**

- 在 BK7258 SDK 中通常使用 `lwip` 的 `socket/connect/send/recv/close`，上面网络层基本可复用（头文件按 SDK 实际 `lwip/sockets.h` 调整）；
- 音频走 I2S DMA，注意发送和采集同线程时 `send` 可能阻塞，建议 `mcu_mic_read` 每次 20ms 一块（320 采样），DMA 双缓冲；
- 若 SDK 的 `send()` 需要先用 `bk_sock_*` 包装，只需保证 `mcu_tcp_*` 接口语义一致即可。

---

## 五、方案二：1 秒分段循环上传（伪流式）

不想一次等 2 秒、或想做按键触发/连续识别时：

1. 每 1 秒采集 16000 采样（32000 字节 PCM），每段用上面同样方式上传（`RECORD_MS` 改为 1000）；
2. 解析返回的 `text`：
   - 空字符串 → 忽略；
   - `"前进"/"后退"/"左转"/"右转"` → 触发动作；
3. 循环调用，每次请求耗时 ≈ 1 秒录音 + 0.2~0.5 秒推理；
4. 建议在上传前做能量/VAD 门限（PCM 绝对值/能量低于阈值直接跳过不发请求），减少延迟和无效请求。

---

## 六、方案三：base64 JSON 文本上传（仅当不支持 multipart 时）

```http
POST /v1/audio/transcriptions/json HTTP/1.1
Host: localhost:8000
Content-Type: application/json
Content-Length: <JSON 体长度>

{
  "file_base64": "<整个 WAV 的 base64>",
  "filename": "mic.wav",
  "model": "sensevoice",
  "language": "zh",
  "response_format": "json"
}
```

- 需要先把 (44 字节 WAV 头 + PCM) 全部算完并 base64 编码后放入 JSON；2 秒约 85KB 字符串，对 MCU RAM 压力大；
- 如果只支持文本发送且内存够用，可以直接用该接口，返回同样是 `{"text":"前进"}`。

---

## 七、已实测验证

用原始 TCP socket 按上面的 multipart 格式（分段发送 20ms 数据块、服务端地址 `localhost:8000`；单片机测试时替换为电脑局域网 IP）模拟单片机上传 `前进_tts_01.wav`（PCM 32630 字节）：

```
HTTP/1.1 200 OK
{"text":"前进"}
Content-Length=33149（前缀 + 44 字节 WAV 头 + 32630 + 结束边界）
总耗时 0.413 秒（含上传 + SenseVoice 推理）
```

同样的请求格式换成 `后退_tts_01.wav` 返回 `{"text":"后退"}`，`noise_03.wav` 返回 `{"text":""}`。

---

## 八、常见问题排查

| 现象 | 排查 |
|---|---|
| 连接超时 / 拒绝连接 | 确认电脑防火墙已放行 8000；确认 MCU 与电脑在同一局域网，且 `SERVER_IP` 是电脑当前局域网 IP（用 `ipconfig` 重新确认，IP 可能被 DHCP 改变）；确认服务监听 `0.0.0.0:8000`；电脑上先访问 `http://localhost:8000/health` 确认服务在运行 |
| 返回 400 / 500 或解析失败 | 确认 `Content-Length` 与实际发送字节数**完全一致**；WAV 头 44 字节字段正确（16k/16bit/mono）；`boundary` 前后要和请求头一致 |
| 返回 `{"text":""}` | 麦克风没采到有效声音/音量太小/声道选错（取到了静音声道）；先用 `前进_tts_01.wav` 让电脑模拟上传验证服务正常 |
| 识别延迟大 | 音频越长推理越慢（CPU）；把 `RECORD_MS` 降到 1000~2000；尽快说完词；考虑只上传检测到语音的段 |
| 识别结果乱/不准 | 麦克风增益、采样率不是 16k、噪声大；MCU 上看 PCM 波形确认音量正常；识别命令词只接受 4 个固定词时可做字符串匹配 |
| 想返回时间戳/时长 | 表单字段 `response_format` 传 `verbose_json`（默认 JSON 只有 text） |
| 想边录边实时返回文字 | 当前接口不支持；需多次 1 秒分段上传或后续增加 WebSocket 流式接口 |

---

## 附：相关地址

- 浏览器上传示例：`http://localhost:8000/demo`
- 接口文档：`http://localhost:8000/docs`
- 局域网其他设备访问时，把上述地址中的 `localhost` 替换为运行 FunASR 电脑的局域网 IP
- 服务端启停脚本：`d:\Github_Resources\FunASR-main\start_funasr.bat` / `stop_funasr.bat`
