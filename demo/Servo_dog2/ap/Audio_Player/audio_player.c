/*
 * SD 卡本地音乐播放器（Helix MP3 + ES8311 自包含版本）
 *
 * 数据通路：
 *   /sd0/<文件名>.mp3 -> VFS 读取 -> Helix MP3 解码 -> ES8311/NS4150B 输出
 *
 * 网页任务只投递命令并读取状态，实际解码和 I2S 写入全部在本文件播放任务中完成，
 * 避免多个任务同时访问 SD 卡、解码器和 I2S 环形缓冲。
 */
#include "audio_player.h"
#include "es8311.h"
#include "sd_card_spi.h"
#include "spectrum.h"
#include "hourly_ca.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <os/os.h>
#include <components/log.h>
#include <components/system.h>
#include <bk_https.h>
// lwIP 的 fcntl 宏会改写随后 VFS 头文件中的声明。
#undef fcntl
#include "bk_posix.h"
#include "audio_osi_wrapper.h"
#include <modules/mp3dec.h>
#include <time/time.h>

// FatFs 导出的 OEM(GBK) -> Unicode 转换函数
extern unsigned short ff_oem2uni(unsigned short oem, unsigned short cp);

#define TAG "music"
#define MAX_TRACKS 64
#define RAW_LEN 64
#define NAME_LEN 128
#define MP3_BUF_SIZE 8192
#define PCM_MAX_SAMPLES (MAX_NSAMP * MAX_NGRAN * MAX_NCHAN)

static const uint32_t hourly_chime_max_bytes = 2U * 1024U * 1024U;

enum {
    CMD_NONE = 0,
    CMD_PLAY,
    CMD_PAUSE,
    CMD_RESUME,
    CMD_STOP,
    CMD_SEEK,
    CMD_VOICE,
    CMD_HOURLY_CHIME,
};

typedef struct {
    uint8_t type;
    uint32_t arg;
} cmd_t;

typedef struct {
    char raw[RAW_LEN];    // FatFs/VFS 使用的 GBK 原始文件名
    char name[NAME_LEN];  // OLED 和网页使用的 UTF-8 文件名
    uint32_t size;
    uint32_t dur_ms;
} track_t;

static track_t s_tracks[MAX_TRACKS];
static track_t s_scan_buf[MAX_TRACKS];
static int s_track_count;
static int s_selected = -1;
static bool s_playing;       // 曲目处于播放/暂停状态
static bool s_paused;        // 当前是否暂停
static bool s_started;       // 是否已经开始过播放
static uint32_t s_pos_ms;    // 当前播放位置，单位 ms
static uint8_t s_vol = 5;    // 网页音量 0~100，默认 5%
static uint8_t s_mode;       // 0 顺序，1 单曲，2 随机
static uint32_t s_start_ratio; // 当前曲目打开时的 seek 百分比 0~100

static beken_mutex_t s_lock;
static beken_thread_t s_task;
static bool s_sd_mounted;

static cmd_t s_cmds[8];
static int s_cmd_head;
static int s_cmd_tail;

static HMP3Decoder s_dec;
static int s_fd = -1;
static int s_cur_idx = -1;
static uint8_t s_mp3_buf[MP3_BUF_SIZE];
static uint8_t *s_ptr = s_mp3_buf;
static int s_bytes_left;
static bool s_i2s_open;
static bool s_voice_playing;      // 当前正在播放语音提示
static bool s_voice_pending;      // 队列里有一条语音提示待播放
static uint16_t s_voice_id;       // 待播放语音编号
static volatile bool s_hourly_playing; // 当前是否为整点报时，单独使用 2 倍数字增益
static bool s_hourly_pending;
static uint8_t s_hourly_hour;
static uint32_t s_rate = 44100;
static uint8_t s_ch = 2;
static int16_t s_pcm[PCM_MAX_SAMPLES];
static uint32_t s_decode_errors;
static volatile bool s_ready;

static bool ensure_sd_mounted(void);

typedef struct {
    int fd;
    bool failed;
    bool finished;
    uint32_t bytes;
    uint32_t start_ms;
} hourly_download_t;

static int x509_time_compare(const mbedtls_x509_time *a, const mbedtls_x509_time *b)
{
    const int av[] = {a->year, a->mon, a->day, a->hour, a->min, a->sec};
    const int bv[] = {b->year, b->mon, b->day, b->hour, b->min, b->sec};

    for (size_t i = 0; i < sizeof(av) / sizeof(av[0]); i++) {
        if (av[i] != bv[i])
            return av[i] < bv[i] ? -1 : 1;
    }
    return 0;
}

static bool x509_time_leap_year(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static uint8_t x509_time_days_in_month(int year, int month)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    if (month == 2 && x509_time_leap_year(year))
        return 29;
    return days[month - 1];
}

static void x509_local_to_utc(mbedtls_x509_time *utc, const struct tm *local)
{
    utc->year = local->tm_year + 1900;
    utc->mon = local->tm_mon + 1;
    utc->day = local->tm_mday;
    utc->hour = local->tm_hour;
    utc->min = local->tm_min;
    utc->sec = local->tm_sec;

    // RTC uses UTC+8, but X.509 validity timestamps are UTC.
    if (utc->hour < 8) {
        utc->hour += 16;
        if (--utc->day == 0) {
            if (--utc->mon == 0) {
                utc->mon = 12;
                utc->year--;
            }
            utc->day = x509_time_days_in_month(utc->year, utc->mon);
        }
    } else {
        utc->hour -= 8;
    }
}

static bool hourly_peer_chain_time_valid(bk_http_client_handle_t client)
{
    const mbedtls_x509_crt *cert;
    struct tm tm;
    mbedtls_x509_time now;

    if (!client || !client->bk_ssl || !client->bk_ssl->tls)
        return false;
    cert = mbedtls_ssl_get_peer_cert(&client->bk_ssl->tls->ssl);
    if (!cert)
        return false;
    if (datetime_get(&tm) != 0)
        return false;

    x509_local_to_utc(&now, &tm);

    for (; cert; cert = cert->next) {
        int from_cmp = x509_time_compare(&now, &cert->valid_from);
        int to_cmp = x509_time_compare(&now, &cert->valid_to);

        if (from_cmp < 0 || to_cmp > 0)
            return false;
    }
    return true;
}

static bk_err_t hourly_download_event(bk_http_client_event_t *evt)
{
    hourly_download_t *download = (hourly_download_t *)evt->user_data;

    if (!download || download->failed)
        return BK_FAIL;
    if ((uint32_t)(rtos_get_time() - download->start_ms) >= 60000U) {
        download->failed = true;
        return BK_FAIL;
    }
    if (evt->event_id == HTTP_EVENT_ERROR)
        download->failed = true;
    if (evt->event_id == HTTP_EVENT_ON_FINISH)
        download->finished = true;
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0) {
        // 拒收错误页面和异常大文件，报时音频最多 2MiB。
        if (!evt->client || evt->client->response->status_code != 200 ||
            download->bytes > hourly_chime_max_bytes ||
            (uint32_t)evt->data_len > hourly_chime_max_bytes - download->bytes) {
            download->failed = true;
            return BK_FAIL;
        }
        sd_bus_lock();
        int written = (int)write(download->fd, evt->data, (size_t)evt->data_len);
        sd_bus_unlock();
        if (written != evt->data_len) {
            download->failed = true;
            return BK_FAIL;
        }
        download->bytes += (uint32_t)written;
    }
    return BK_OK;
}

static bool download_hourly_chime(uint8_t hour, char *path, size_t path_size)
{
    char url[96];
    hourly_download_t download = { .fd = -1 };
    bk_http_input_t cfg = {0};
    bk_http_client_handle_t client;
    int len;
    int status = 0;
    bk_err_t ret;

    if (hour > 23 || !path || path_size == 0)
        return false;
    if (!ensure_sd_mounted())
        return false;
    len = snprintf(url, sizeof(url), "https://cdn.xxhzm.cn/api/time/%02u.mp3", (unsigned int)hour);
    if (len < 0 || (size_t)len >= sizeof(url))
        return false;

    snprintf(path, path_size, "/sd0/hourly_chime.mp3");
    sd_bus_lock();
    download.fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    sd_bus_unlock();
    if (download.fd < 0) {
        BK_LOGE(TAG, "hourly chime file open failed\r\n");
        return false;
    }

    cfg.url = url;
    cfg.cert_pem = hourly_ca;
    cfg.method = HTTP_METHOD_GET;
    cfg.type = HTTP_TRANSPORT_OVER_SSL;
    cfg.timeout_ms = 12000;
    cfg.buffer_size = 1024;
    cfg.buffer_size_tx = 512;
    cfg.disable_auto_redirect = true;
    cfg.event_handler = hourly_download_event;
    cfg.user_data = &download;
    download.start_ms = rtos_get_time();
    client = bk_http_client_init(&cfg);
    if (!client) {
        download.failed = true;
        ret = BK_FAIL;
    } else {
        ret = bk_http_client_connect(client);
        // SDK 的 cert_pem 分支使用 VERIFY_OPTIONAL，发送 GET 前显式拒绝校验失败。
        if (ret == BK_OK) {
            uint32_t flags = UINT32_MAX;
            bool valid = hourly_peer_chain_time_valid(client);

            if (client->bk_ssl && client->bk_ssl->tls)
                flags = mbedtls_ssl_get_verify_result(&client->bk_ssl->tls->ssl);
            if (flags != 0 || !valid) {
                BK_LOGE(TAG, "hourly chime TLS certificate rejected\r\n");
                ret = BK_FAIL;
            }
        }
        if (ret == BK_OK)
            ret = bk_http_client_perform(client);
        status = client->response->status_code;
        bk_http_client_cleanup(client);
    }

    sd_bus_lock();
    int closed = close(download.fd);
    if (ret != BK_OK || status != 200 || download.failed || !download.finished ||
        download.bytes < 128 || closed < 0) {
        unlink(path);
        sd_bus_unlock();
        BK_LOGE(TAG, "hourly chime download failed: ret=%d status=%d bytes=%u\r\n",
                ret, status, (unsigned int)download.bytes);
        return false;
    }
    sd_bus_unlock();

    return true;
}

static void state_lock(void)
{
    if (s_lock)
        rtos_lock_mutex(&s_lock);
}

static void state_unlock(void)
{
    if (s_lock)
        rtos_unlock_mutex(&s_lock);
}

static uint8_t web_to_hw_volume(uint8_t web)
{
    if (web == 0)
        return 0;
    if (web > 100)
        web = 100;
    uint32_t hw = ((uint32_t)web * web * ES8311_VOLUME_MAX + 5000U) / 10000U;

    if (hw == 0)
        hw = 1;
    if (hw > ES8311_VOLUME_MAX)
        hw = ES8311_VOLUME_MAX;
    return (uint8_t)hw;
}

static uint8_t playback_hw_volume(void)
{
    uint8_t vol;

    state_lock();
    vol = s_vol;
    state_unlock();
    uint8_t hw = web_to_hw_volume(vol);

    if (s_hourly_playing) {
        uint16_t boosted = (uint16_t)hw * 2U;

        hw = boosted > ES8311_VOLUME_MAX ? ES8311_VOLUME_MAX : (uint8_t)boosted;
    }
    return hw;
}

/* ---------- 命令队列 ---------- */

static bool push_cmd(uint8_t type, uint32_t arg)
{
    bool ok = false;

    state_lock();
    int next = (s_cmd_tail + 1) % (int)(sizeof(s_cmds) / sizeof(s_cmds[0]));
    if (next == s_cmd_head) {
        if (type == CMD_HOURLY_CHIME) {
            state_unlock();
            return false;
        }
        // 队列满时丢弃最旧命令，保证网页暂停/播放请求不会一直失败
        s_cmd_head = (s_cmd_head + 1) % (int)(sizeof(s_cmds) / sizeof(s_cmds[0]));
    }
    s_cmds[s_cmd_tail].type = type;
    s_cmds[s_cmd_tail].arg = arg;
    s_cmd_tail = next;
    ok = true;
    state_unlock();
    return ok;
}

static bool pop_cmd(cmd_t *cmd)
{
    bool ok = false;

    state_lock();
    if (s_cmd_head != s_cmd_tail) {
        *cmd = s_cmds[s_cmd_head];
        s_cmd_head = (s_cmd_head + 1) % (int)(sizeof(s_cmds) / sizeof(s_cmds[0]));
        ok = true;
    }
    state_unlock();
    return ok;
}

/* ---------- SD 卡挂载、扫描和文件名编码 ---------- */

static bool ensure_sd_mounted(void)
{
    if (s_sd_mounted)
        return true;

    sd_bus_lock();
    if (!s_sd_mounted) {
        if (sd_mount() == 0)
            s_sd_mounted = true;
        else
            BK_LOGW(TAG, "SD mount failed\r\n");
    }
    sd_bus_unlock();
    return s_sd_mounted;
}

static bool has_mp3_ext(const char *name)
{
    const char *dot = strrchr(name, '.');

    return dot && strcasecmp(dot, ".mp3") == 0;
}

/*
 * FatFs 当前配置 FF_LFN_UNICODE=0 / FF_CODE_PAGE=936，
 * readdir 返回的是 GBK 字节而不是 UTF-8；这里用 FatFs 自带码表转成 UTF-8，
 * 否则网页 JSON 和 OLED 都会显示乱码，而且网页回传的文件名无法匹配。
 */
static void gbk_to_utf8(const char *src, char *dst, size_t size)
{
    const unsigned char *p = (const unsigned char *)src;
    size_t out = 0;

    if (!dst || size == 0)
        return;
    while (*p && out + 1 < size) {
        uint32_t cp;

        if (*p < 0x80) {
            cp = *p++;
        } else if (p[1]) {
            uint16_t oem = ((uint16_t)p[0] << 8) | p[1];
            uint32_t uni = (uint32_t)ff_oem2uni(oem, 936);

            cp = uni ? uni : '?';
            p += 2;
        } else {
            cp = '?';
            p++;
        }

        if (cp < 0x80) {
            dst[out++] = (char)cp;
        } else if (cp < 0x800) {
            if (out + 2 >= size)
                break;
            dst[out++] = (char)(0xC0 | (cp >> 6));
            dst[out++] = (char)(0x80 | (cp & 0x3F));
        } else {
            if (out + 3 >= size)
                break;
            dst[out++] = (char)(0xE0 | (cp >> 12));
            dst[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[out++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    dst[out] = '\0';
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

/*
 * 解析 MP3 时长：
 *   1. 跳过 ID3v2 标签，扣除文件末尾 128 字节 ID3v1；
 *   2. 找到第一个合法 MPEG 帧头；
 *   3. 优先读 Xing/Info 或 VBRI 头里的总帧数，VBR 文件也能得到准确时长；
 *   4. 没有 VBR 头时按第一帧码率做 CBR 估算。
 * 调用者需已持有 SD 总线锁。
 */
static uint32_t mp3_duration_ms(int fd, uint32_t size)
{
    static const uint16_t br_mpeg1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const uint16_t br_mpeg2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    static const uint32_t sr_mpeg1[3] = {44100, 48000, 32000};
    static const uint32_t sr_mpeg2[3] = {22050, 24000, 16000};
    static const uint32_t sr_mpeg25[3] = {11025, 12000, 8000};
    uint8_t tag[10];
    uint8_t buf[512];
    uint32_t data_start = 0;
    uint32_t data_end = size;

    if (lseek(fd, 0, SEEK_SET) < 0)
        return 0;
    if (read(fd, tag, sizeof(tag)) == (ssize_t)sizeof(tag) &&
        memcmp(tag, "ID3", 3) == 0) {
        data_start = (((uint32_t)(tag[6] & 0x7F) << 21) |
                      ((uint32_t)(tag[7] & 0x7F) << 14) |
                      ((uint32_t)(tag[8] & 0x7F) << 7) |
                      (uint32_t)(tag[9] & 0x7F)) + 10;
    }
    if (size > 128 && lseek(fd, (off_t)(size - 128), SEEK_SET) >= 0 &&
        read(fd, tag, 3) == 3 && memcmp(tag, "TAG", 3) == 0) {
        data_end = size - 128;
    }

    if (lseek(fd, (off_t)data_start, SEEK_SET) < 0)
        return 0;
    int n = (int)read(fd, buf, sizeof(buf));
    if (n < 4)
        return 0;

    int pos = -1;
    uint32_t bitrate = 128000;
    uint32_t sr = 44100;
    uint32_t spf = 1152;
    uint32_t version = 0;
    uint32_t chans = 2;

    for (int i = 0; i + 4 <= n; i++) {
        if (buf[i] != 0xFF || (buf[i + 1] & 0xE0) != 0xE0)
            continue;
        uint32_t ver = (buf[i + 1] >> 3) & 0x3;
        uint32_t layer = (buf[i + 1] >> 1) & 0x3;
        uint32_t bri = (buf[i + 2] >> 4) & 0xF;
        uint32_t sri = (buf[i + 2] >> 2) & 0x3;
        if (ver == 1 || layer != 1 || bri == 0 || bri == 15 || sri == 3)
            continue;

        version = ver;
        bitrate = (uint32_t)(ver == 3 ? br_mpeg1[bri] : br_mpeg2[bri]) * 1000U;
        sr = ver == 3 ? sr_mpeg1[sri] : (ver == 2 ? sr_mpeg2[sri] : sr_mpeg25[sri]);
        spf = ver == 3 ? 1152 : 576;
        chans = (((buf[i + 3] >> 6) & 0x3) == 3) ? 1 : 2;
        pos = i;
        break;
    }

    if (pos < 0 || bitrate == 0 || sr == 0)
        return (uint32_t)((uint64_t)(data_end > data_start ? data_end - data_start : size) * 8 * 1000 / 128000);

    // Xing/Info 头位于第一帧 side info 之后，包含 VBR 总帧数
    uint32_t side = (version == 3) ? (chans == 1 ? 17 : 32) : (chans == 1 ? 9 : 17);
    uint32_t off = (uint32_t)pos + 4 + side;
    if (off + 8 <= (uint32_t)n &&
        (memcmp(buf + off, "Xing", 4) == 0 || memcmp(buf + off, "Info", 4) == 0)) {
        uint32_t flags = be32(buf + off + 4);
        if ((flags & 0x01) && off + 12 <= (uint32_t)n) {
            uint32_t frames = be32(buf + off + 8);
            if (frames > 0)
                return (uint32_t)((uint64_t)frames * spf * 1000 / sr);
        }
    }
    // VBRI 头固定在第一帧头后 32 字节处
    off = (uint32_t)pos + 4 + 32;
    if (off + 18 <= (uint32_t)n && memcmp(buf + off, "VBRI", 4) == 0) {
        uint32_t frames = be32(buf + off + 14);
        if (frames > 0)
            return (uint32_t)((uint64_t)frames * spf * 1000 / sr);
    }

    uint32_t bytes = data_end > data_start ? data_end - data_start : size;
    return (uint32_t)((uint64_t)bytes * 8 * 1000 / bitrate);
}

static int track_cmp(const void *a, const void *b)
{
    const track_t *ta = (const track_t *)a;
    const track_t *tb = (const track_t *)b;

    return strcasecmp(ta->name, tb->name);
}

/*
 * 扫描 /sd0 根目录的 MP3 文件，读取文件大小并计算时长。
 * 正在播放/暂停时直接返回现有曲目数，避免打断当前解码或并发访问 SD 卡。
 * 副作用：挂载 SD 卡、占用 SD 总线锁，更新 s_tracks 列表。
 */
int audio_player_rescan(void)
{
    if (!s_lock)
        return 0;

    state_lock();
    bool busy = s_playing || s_paused;
    int count = s_track_count;
    state_unlock();
    if (busy)
        return count;

    if (!ensure_sd_mounted())
        return 0;

    int found = 0;
    char path[160];

    sd_bus_lock();
    DIR *dir = opendir("/sd0");
    if (dir) {
        struct dirent *entry;

        while ((entry = readdir(dir)) != NULL && found < MAX_TRACKS) {
            if (entry->d_type == DT_DIR || !has_mp3_ext(entry->d_name))
                continue;
            if (strcasecmp(entry->d_name, "hourly_chime.mp3") == 0)
                continue;
            if (strlen(entry->d_name) >= RAW_LEN)
                continue;

            snprintf(path, sizeof(path), "/sd0/%s", entry->d_name);
            int fd = open(path, O_RDONLY);
            if (fd < 0)
                continue;
            off_t sz = lseek(fd, 0, SEEK_END);
            if (sz > 0) {
                snprintf(s_scan_buf[found].raw, sizeof(s_scan_buf[found].raw),
                         "%s", entry->d_name);
                gbk_to_utf8(s_scan_buf[found].raw, s_scan_buf[found].name,
                            sizeof(s_scan_buf[found].name));
                s_scan_buf[found].size = (uint32_t)sz;
                s_scan_buf[found].dur_ms = mp3_duration_ms(fd, (uint32_t)sz);
                found++;
            }
            close(fd);
        }
        closedir(dir);
    }
    sd_bus_unlock();

    if (found > 1)
        qsort(s_scan_buf, (size_t)found, sizeof(track_t), track_cmp);

    state_lock();
    if (found > 0)
        memcpy(s_tracks, s_scan_buf, (size_t)found * sizeof(track_t));
    s_track_count = found;
    if (s_selected < 0 || s_selected >= found) {
        s_selected = -1;
        s_pos_ms = 0;
    }
    count = s_track_count;
    state_unlock();

    BK_LOGI(TAG, "scan /sd0: %d mp3 files\r\n", count);
    return count;
}

/* ---------- 播放任务 ---------- */

static void close_track(void)
{
    if (s_i2s_open) {
        es8311_drain();
        es8311_close();
        s_i2s_open = false;
    }
    if (s_fd >= 0) {
        sd_bus_lock();
        close(s_fd);
        sd_bus_unlock();
        s_fd = -1;
    }
    if (s_dec) {
        MP3FreeDecoder(s_dec);
        s_dec = NULL;
    }
    s_cur_idx = -1;
    s_ptr = s_mp3_buf;
    s_bytes_left = 0;
}

static bool refill_mp3(void)
{
    if (s_fd < 0)
        return false;

    if (s_bytes_left > 0 && s_ptr != s_mp3_buf)
        memmove(s_mp3_buf, s_ptr, (size_t)s_bytes_left);
    s_ptr = s_mp3_buf;

    int space = MP3_BUF_SIZE - s_bytes_left;
    if (space <= 0)
        return false;

    sd_bus_lock();
    int n = (int)read(s_fd, s_mp3_buf + s_bytes_left, (size_t)space);
    sd_bus_unlock();
    if (n <= 0)
        return false;

    s_bytes_left += n;
    return true;
}

/* 在一个目录中按数字前缀查找语音文件。调用者需持有 SD 总线锁。 */
static bool find_voice_in_dir(const char *dir_path, uint16_t id, char *path, size_t size)
{
    DIR *dir;
    struct dirent *entry;

    dir = opendir(dir_path);
    if (!dir)
        return false;
    while ((entry = readdir(dir)) != NULL) {
        const char *p = entry->d_name;
        uint32_t num = 0;
        int n;

        if (entry->d_type == DT_DIR || !has_mp3_ext(entry->d_name))
            continue;
        if (*p < '0' || *p > '9')
            continue;
        while (*p >= '0' && *p <= '9') {
            if (num > 6553U || (num == 6553U && (uint32_t)(*p - '0') > 5U)) {
                num = 65536U;
                break;
            }
            num = num * 10U + (uint32_t)(*p - '0');
            p++;
        }
        if (num != id)
            continue;
        n = snprintf(path, size, "%s/%s", dir_path, entry->d_name);
        if (n < 0 || (size_t)n >= size)
            continue;
        closedir(dir);
        return true;
    }
    closedir(dir);
    return false;
}

/*
 * 在 SD 卡中按编号查找语音文件。优先使用固定目录，找不到时扫描一级子目录。
 * 返回 true 表示找到并写入 path。
 */
static bool find_voice_path(uint16_t id, char *path, size_t size)
{
    static const char *preferred_dir = "/sd0/ServoDog_Audio";
    char dirs[8][256];
    size_t dir_count = 0;
    bool found = false;

    if (id == 0 || !ensure_sd_mounted())
        return false;

    sd_bus_lock();

    /* 兼容说明文档推荐的目录名，也保留原来的固定目录约定。 */
    found = find_voice_in_dir(preferred_dir, id, path, size);

    /* 也允许用户把语音文件直接放在 SD 卡根目录。 */
    if (!found)
        found = find_voice_in_dir("/sd0", id, path, size);

    /*
     * 用户常把资料目录原样复制到 SD 卡，例如“语音”目录。目录名可能是
     * GBK，不能在源码中写死中文，因此扫描 /sd0 下的一级子目录。
     */
    if (!found) {
        DIR *root = opendir("/sd0");
        struct dirent *entry;

        if (root) {
            while (dir_count < sizeof(dirs) / sizeof(dirs[0]) &&
                   (entry = readdir(root)) != NULL) {
                int n;

                if (entry->d_type != DT_DIR || entry->d_name[0] == '.')
                    continue;
                n = snprintf(dirs[dir_count], sizeof(dirs[dir_count]),
                             "/sd0/%s", entry->d_name);
                if (n > 0 && (size_t)n < sizeof(dirs[dir_count]))
                    dir_count++;
            }
            closedir(root);
        }
        for (size_t i = 0; i < dir_count && !found; i++)
            found = find_voice_in_dir(dirs[i], id, path, size);
    }
    sd_bus_unlock();

    if (!found)
        BK_LOGW(TAG, "voice %u.mp3 not found under /sd0\r\n", (unsigned int)id);
    else
        BK_LOGI(TAG, "voice %u -> %s\r\n", (unsigned int)id, path);
    return found;
}

static bool open_path(const char *path, uint32_t ratio)
{
    uint8_t hdr[10];
    int fd = -1;
    off_t data_start = 0;

    if (!path || !path[0])
        return false;

    close_track();

    sd_bus_lock();
    fd = open(path, O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, hdr, sizeof(hdr));
        if (n == (int)sizeof(hdr) && memcmp(hdr, "ID3", 3) == 0) {
            data_start = 10 + (((uint32_t)(hdr[6] & 0x7F) << 21) |
                               ((uint32_t)(hdr[7] & 0x7F) << 14) |
                               ((uint32_t)(hdr[8] & 0x7F) << 7) |
                               (uint32_t)(hdr[9] & 0x7F));
        }
        lseek(fd, data_start, SEEK_SET);
        if (ratio > 100)
            ratio = 100;
        if (ratio > 0) {
            off_t end = lseek(fd, 0, SEEK_END);
            if (end > data_start) {
                off_t target = data_start + (end - data_start) * (off_t)ratio / 100;
                lseek(fd, target, SEEK_SET);
            }
        }
    }
    sd_bus_unlock();

    if (fd < 0)
        return false;

    s_dec = MP3InitDecoder();
    if (!s_dec) {
        sd_bus_lock();
        close(fd);
        sd_bus_unlock();
        return false;
    }

    s_fd = fd;
    s_cur_idx = -1;
    s_ptr = s_mp3_buf;
    s_bytes_left = 0;
    s_i2s_open = false;
    s_start_ratio = ratio;
    s_decode_errors = 0;

    BK_LOGI(TAG, "play %s\r\n", path);
    return true;
}

static bool open_track(int idx, uint32_t ratio)
{
    char path[256];

    if (idx < 0 || idx >= s_track_count)
        return false;
    snprintf(path, sizeof(path), "/sd0/%s", s_tracks[idx].raw);
    if (!open_path(path, ratio))
        return false;
    s_cur_idx = idx;
    state_lock();
    s_pos_ms = (uint32_t)((uint64_t)s_tracks[idx].dur_ms * ratio / 100U);
    state_unlock();
    return true;
}

/*
 * 解码一帧并写入 ES8311。
 * 返回 1=成功输出一帧，0=需要继续读数据，2=文件结束，-1=致命错误。
 */
static int decode_frame(void)
{
    if (!s_dec || s_fd < 0)
        return -1;

    for (;;) {
        // 解码前保证缓冲里至少有两帧主数据，避免 MP3Decode 在半帧数据上解出错误 Huffman 码
        if (s_bytes_left < 2 * MAINBUF_SIZE) {
            if (!refill_mp3() && s_bytes_left < 4)
                return 2;
        }
        if (s_bytes_left < 4) {
            if (!refill_mp3())
                return 2;
        }

        int off = MP3FindSyncWord(s_ptr, s_bytes_left);
        if (off < 0) {
            if (s_bytes_left > 3) {
                s_ptr += s_bytes_left - 3;
                s_bytes_left = 3;
            }
            if (!refill_mp3())
                return 2;
            continue;
        }
        if (off > 0) {
            s_ptr += off;
            s_bytes_left -= off;
        }

        uint8_t *prev_ptr = s_ptr;
        int prev_left = s_bytes_left;
        int err = MP3Decode(s_dec, &s_ptr, &s_bytes_left, s_pcm, 0);
        if (err == ERR_MP3_INDATA_UNDERFLOW) {
            if (s_decode_errors++ < 3)
                BK_LOGW(TAG, "mp3 input underflow: left=%d\r\n", s_bytes_left);
            if (!refill_mp3())
                return 2;
            continue;
        }
        if (err == ERR_MP3_MAINDATA_UNDERFLOW) {
            /*
             * 首帧可能依赖前一帧的 bit reservoir。Helix 在这种情况下可能
             * 不消费输入指针，必须跳过当前帧重新同步，不能反复解同一帧。
             */
            if (s_decode_errors++ < 3)
                BK_LOGW(TAG, "mp3 main-data underflow: left=%d\r\n", s_bytes_left);
            if (s_ptr == prev_ptr && s_bytes_left == prev_left) {
                int next = s_bytes_left > 1 ?
                           MP3FindSyncWord(s_ptr + 1, s_bytes_left - 1) : -1;
                if (next >= 0) {
                    s_ptr += next + 1;
                    s_bytes_left -= next + 1;
                } else if (s_bytes_left > 3) {
                    s_ptr += s_bytes_left - 3;
                    s_bytes_left = 3;
                    if (!refill_mp3())
                        return 2;
                } else if (!refill_mp3()) {
                    return 2;
                }
            }
            continue;
        }
        if (err != ERR_MP3_NONE) {
            if (s_decode_errors++ < 5)
                BK_LOGW(TAG, "mp3 decode error=%d: left=%d\r\n", err, s_bytes_left);
            int next = s_bytes_left > 1 ?
                       MP3FindSyncWord(s_ptr + 1, s_bytes_left - 1) : -1;
            if (next >= 0) {
                s_ptr += next + 1;
                s_bytes_left -= next + 1;
            } else if (s_bytes_left > 3) {
                s_ptr += s_bytes_left - 3;
                s_bytes_left = 3;
                if (!refill_mp3())
                    return 2;
            } else if (!refill_mp3()) {
                return 2;
            }
            continue;
        }

        MP3FrameInfo info;
        MP3GetLastFrameInfo(s_dec, &info);
        int chans = info.nChans > 0 ? info.nChans : 1;
        int frames = info.outputSamps / chans;
        if (frames <= 0 || info.samprate <= 0)
            continue;

        if (s_i2s_open && (s_rate != (uint32_t)info.samprate || s_ch != (uint8_t)chans)) {
            es8311_drain();
            es8311_close();
            s_i2s_open = false;
        }
        s_rate = (uint32_t)info.samprate;
        s_ch = (uint8_t)chans;

        if (!s_i2s_open) {
            if (es8311_open(s_rate) != BK_OK) {
                BK_LOGE(TAG, "es8311 open failed, rate=%u\r\n", (unsigned int)s_rate);
                rtos_delay_milliseconds(50);
                continue;
            }
            // 语音提示和音乐统一使用网页音量，避免切换内容时音量突然变大。
            es8311_set_volume(playback_hw_volume());
            s_i2s_open = true;
        }

        int written = es8311_write_pcm(s_pcm, (uint32_t)frames, s_ch);
        if (written != frames) {
            BK_LOGW(TAG, "pcm output failed, reopen i2s next frame\r\n");
            s_i2s_open = false;
            return 0;
        }
        if (!s_voice_playing) {
            spectrum_feed(s_pcm, (uint32_t)frames, s_ch, s_rate);
            state_lock();
            s_pos_ms += (uint32_t)((uint64_t)frames * 1000U / s_rate);
            state_unlock();
        }
        return 1;
    }
}

static void track_finished(bool failed)
{
    int idx, count, mode, next;

    state_lock();
    idx = s_selected;
    count = s_track_count;
    mode = s_mode;
    state_unlock();

    if (count <= 0) {
        state_lock();
        s_playing = false;
        s_paused = false;
        s_selected = -1;
        s_pos_ms = 0;
        state_unlock();
        close_track();
        return;
    }

    if (mode == 1 && !failed) {
        next = idx;
    } else if (mode == 2) {
        next = (int)(rand() % count);
        if (next == idx && count > 1)
            next = (next + 1) % count;
    } else {
        next = (idx + 1) % count;
    }

    state_lock();
    s_selected = next;
    s_pos_ms = 0;
    s_playing = true;
    s_paused = false;
    s_started = true;
    state_unlock();

    s_start_ratio = 0;
    close_track();
    if (failed)
        rtos_delay_milliseconds(50);   // 坏文件切歌时让出 CPU，避免连续失败空转
}

static void handle_command(const cmd_t *cmd)
{
    int idx;
    uint32_t ratio;

    switch (cmd->type) {
    case CMD_PLAY:
        idx = (int)cmd->arg;
        state_lock();
        if (idx >= 0 && idx < s_track_count) {
            s_selected = idx;
            s_playing = true;
            s_paused = false;
            s_started = true;
            s_pos_ms = 0;
        }
        state_unlock();
        s_start_ratio = 0;
        close_track();
        break;

    case CMD_PAUSE:
        state_lock();
        if (s_playing)
            s_paused = true;
        state_unlock();
        break;

    case CMD_RESUME: {
        bool restart = false;

        state_lock();
        if (s_selected >= 0) {
            if (!s_playing) {
                s_playing = true;
                s_paused = false;
                s_pos_ms = 0;
                s_start_ratio = 0;
                restart = true;
            } else {
                s_paused = false;
            }
        }
        state_unlock();
        if (restart)
            close_track();
        break;
    }

    case CMD_STOP:
        state_lock();
        s_playing = false;
        s_paused = false;
        s_started = false;
        s_selected = -1;
        s_pos_ms = 0;
        state_unlock();
        s_start_ratio = 0;
        close_track();
        break;

    case CMD_VOICE:
        state_lock();
        s_voice_id = (uint16_t)cmd->arg;
        s_voice_pending = true;
        if (s_playing && !s_paused)
            s_paused = true;   // 语音提示打断音乐，语音结束后音乐保持暂停，恢复表情界面
        state_unlock();
        break;

    case CMD_HOURLY_CHIME:
        state_lock();
        s_hourly_hour = (uint8_t)cmd->arg;
        s_hourly_pending = true;
        if (s_playing && !s_paused)
            s_paused = true;
        state_unlock();
        break;

    case CMD_SEEK:
        ratio = cmd->arg > 100 ? 100 : cmd->arg;
        state_lock();
        idx = s_selected;
        if (idx >= 0 && idx < s_track_count) {
            s_pos_ms = (uint32_t)((uint64_t)s_tracks[idx].dur_ms * ratio / 100U);
            s_start_ratio = ratio;
        }
        state_unlock();
        close_track();
        break;

    default:
        break;
    }
}

static void player_task(void *arg)
{
    (void)arg;

    while (1) {
        cmd_t cmd;

        while (pop_cmd(&cmd))
            handle_command(&cmd);

        bool playing, paused;
        bool voice_pending;
        bool hourly_pending;
        uint8_t hourly_hour;
        uint16_t voice_id;
        int sel;

        state_lock();
        playing = s_playing;
        paused = s_paused;
        sel = s_selected;
        voice_pending = s_voice_pending;
        // 动作语音先播放，待播报时保留到语音结束，避免同轮处理命令时静默丢失。
        hourly_pending = s_hourly_pending && !voice_pending && !s_voice_playing;
        hourly_hour = s_hourly_hour;
        voice_id = s_voice_id;
        if (voice_pending)
            s_voice_pending = false;
        if (hourly_pending)
            s_hourly_pending = false;
        state_unlock();

        if (voice_pending) {
            char path[256];

            close_track();
            s_voice_playing = false;
            s_hourly_playing = false;
            if (find_voice_path(voice_id, path, sizeof(path))) {
                if (open_path(path, 0)) {
                    s_voice_playing = true;
                    BK_LOGI(TAG, "voice play %s\r\n", path);
                } else {
                    BK_LOGE(TAG, "voice open failed: %s\r\n", path);
                }
            } else {
                BK_LOGW(TAG, "voice file %u not found\r\n", (unsigned int)voice_id);
            }
            continue;
        }

        if (hourly_pending) {
            char path[128];
            bool downloaded = false;

            close_track();
            s_voice_playing = false;
            s_hourly_playing = false;
            for (uint8_t attempt = 0; attempt < 3; attempt++) {
                if (download_hourly_chime(hourly_hour, path, sizeof(path))) {
                    downloaded = true;
                    break;
                }
                if (attempt < 2)
                    rtos_delay_milliseconds(1000);   // 网络瞬断时重试间隔 1s
            }
            if (downloaded && open_path(path, 0)) {
                s_hourly_playing = true;
                s_voice_playing = true;
            } else {
                BK_LOGE(TAG, "hourly voice failed: %02u\r\n", (unsigned int)hourly_hour);
            }
            continue;
        }

        if (s_voice_playing) {
            int ret = decode_frame();
            if (ret == 2 || ret < 0) {
                close_track();
                s_voice_playing = false;
                s_hourly_playing = false;
            }
            continue;
        }

        if (!playing || paused) {
            if (s_i2s_open) {
                es8311_drain();
                es8311_close();
                s_i2s_open = false;
            }
            rtos_delay_milliseconds(20);
            continue;
        }

        if (s_fd < 0 || s_cur_idx != sel) {
            if (!open_track(sel, s_start_ratio)) {
                BK_LOGE(TAG, "open track %d failed\r\n", sel);
                track_finished(true);
            }
            continue;
        }

        int ret = decode_frame();
        if (ret == 2)
            track_finished(false);
        else if (ret < 0)
            track_finished(true);
    }
}

/* ---------- 对外接口 ---------- */

void audio_player_init(void)
{
    bk_err_t ret;

    if (s_lock)
        return;

    sd_bus_lock_init();
    ret = rtos_init_mutex(&s_lock);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "player mutex init failed, ret=%d\r\n", ret);
        s_lock = NULL;
        return;
    }

    // Helix 解码库通过 audio_osi 回调申请内存，必须在 MP3InitDecoder 前注册
    ret = bk_audio_osi_funcs_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "audio osi init failed, ret=%d\r\n", ret);
        rtos_deinit_mutex(&s_lock);
        s_lock = NULL;
        return;
    }

    audio_player_rescan();
    // 解码会持续访问 SD 卡和做 MP3 运算，固定到 CPU1，避免抢占 CPU0 的舵机定时器。
    ret = rtos_core1_create_thread(&s_task, BEKEN_DEFAULT_WORKER_PRIORITY,
                                   "music", player_task, 8192, NULL);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "create player task failed, ret=%d\r\n", ret);
        rtos_deinit_mutex(&s_lock);
        s_lock = NULL;
        s_task = NULL;
    } else {
        s_ready = true;
    }
}

bool audio_player_is_active(void)
{
    bool active;

    if (!s_lock)
        return false;
    state_lock();
    active = s_playing && !s_paused && !s_voice_playing && !s_voice_pending;
    state_unlock();
    return active;
}

bool audio_player_play(uint16_t id)
{
    if (!s_lock || id == 0)
        return false;
    BK_LOGI(TAG, "voice request id=%u\r\n", (unsigned int)id);
    return push_cmd(CMD_VOICE, id);
}

bool audio_player_play_hourly_chime(uint8_t hour)
{
    if (!s_lock || !s_ready || hour > 23)
        return false;
    return push_cmd(CMD_HOURLY_CHIME, hour);
}

bool audio_player_play_file(const char *name)
{
    int idx = -1;

    if (!name || !s_lock)
        return false;

    state_lock();
    for (int i = 0; i < s_track_count; i++) {
        if (strcmp(s_tracks[i].name, name) == 0) {
            idx = i;
            break;
        }
    }
    if (idx >= 0) {
        s_selected = idx;
        s_playing = true;
        s_paused = false;
        s_started = true;
        s_pos_ms = 0;
    }
    state_unlock();

    if (idx < 0) {
        BK_LOGW(TAG, "play request not found: %s\r\n", name);
        return false;
    }

    BK_LOGI(TAG, "play request: %s -> idx %d\r\n", name, idx);
    return push_cmd(CMD_PLAY, (uint32_t)idx);
}

bool audio_player_pause(void)
{
    if (!s_lock)
        return false;
    BK_LOGI(TAG, "pause request\r\n");
    return push_cmd(CMD_PAUSE, 0);
}

bool audio_player_resume(void)
{
    if (!s_lock)
        return false;
    BK_LOGI(TAG, "resume request\r\n");
    return push_cmd(CMD_RESUME, 0);
}

bool audio_player_stop(void)
{
    if (!s_lock)
        return false;
    return push_cmd(CMD_STOP, 0);
}

bool audio_player_seek(uint32_t ratio)
{
    if (!s_lock)
        return false;
    if (ratio > 100)
        ratio = 100;
    return push_cmd(CMD_SEEK, ratio);
}

bool audio_player_set_volume(uint8_t level)
{
    if (level > 100)
        level = 100;
    state_lock();
    s_vol = level;
    state_unlock();
    uint8_t hw = playback_hw_volume();
    es8311_set_volume(hw);
    BK_LOGI(TAG, "volume %u%% -> hw %u/127\r\n", (unsigned int)level, (unsigned int)hw);
    return true;
}

bool audio_player_set_mode(uint8_t mode)
{
    if (mode > 2)
        mode = 2;
    state_lock();
    s_mode = mode;
    state_unlock();
    return true;
}

bool audio_player_get_current(char *name, size_t size)
{
    bool has = false;

    if (!name || size == 0 || !s_lock)
        return false;
    state_lock();
    if (s_selected >= 0 && s_selected < s_track_count) {
        snprintf(name, size, "%s", s_tracks[s_selected].name);
        has = true;
    }
    state_unlock();
    return has;
}

/* ---------- JSON 输出 ---------- */

static int json_escape(char *dst, size_t size, const char *src)
{
    size_t out = 0;

    while (*src) {
        unsigned char c = (unsigned char)*src++;
        char tmp[7];
        size_t len = 0;

        if (c == '"' || c == '\\') {
            tmp[0] = '\\';
            tmp[1] = (char)c;
            len = 2;
        } else if (c < 0x20) {
            len = (size_t)snprintf(tmp, sizeof(tmp), "\\u%04x", c);
        } else {
            tmp[0] = (char)c;
            len = 1;
        }
        if (out + len >= size)
            return -1;
        memcpy(dst + out, tmp, len);
        out += len;
    }
    if (out < size)
        dst[out] = '\0';
    return (int)out;
}

int audio_player_list_json(char *buf, size_t size)
{
    if (!buf || size == 0)
        return -1;
    audio_player_rescan();

    size_t pos = 0;
    int n = snprintf(buf, size, "{\"files\":[");
    if (n < 0 || (size_t)n >= size)
        return -1;
    pos = (size_t)n;

    state_lock();
    for (int i = 0; i < s_track_count; i++) {
        n = snprintf(buf + pos, size - pos, "%s{\"name\":\"", i ? "," : "");
        if (n < 0 || pos + (size_t)n >= size) {
            state_unlock();
            return -1;
        }
        pos += (size_t)n;
        int esc = json_escape(buf + pos, size - pos, s_tracks[i].name);
        if (esc < 0) {
            state_unlock();
            return -1;
        }
        pos += (size_t)esc;
        n = snprintf(buf + pos, size - pos, "\",\"dur\":%u}",
                     (unsigned int)(s_tracks[i].dur_ms / 1000));
        if (n < 0 || pos + (size_t)n >= size) {
            state_unlock();
            return -1;
        }
        pos += (size_t)n;
    }
    state_unlock();

    n = snprintf(buf + pos, size - pos, "]}");
    if (n < 0 || pos + (size_t)n >= size)
        return -1;
    return (int)(pos + (size_t)n);
}

int audio_player_state_json(char *buf, size_t size)
{
    char file[NAME_LEN * 2];
    bool playing;
    uint32_t pos_ms;
    uint32_t dur_ms;
    uint8_t vol;
    uint8_t mode;
    int idx;

    if (!buf || size == 0 || !s_lock)
        return -1;

    state_lock();
    playing = s_playing && !s_paused;
    idx = s_selected;
    dur_ms = (idx >= 0 && idx < s_track_count) ? s_tracks[idx].dur_ms : 0;
    pos_ms = s_pos_ms;
    vol = s_vol;
    mode = s_mode;
    file[0] = '\0';
    if (idx >= 0 && idx < s_track_count) {
        if (json_escape(file, sizeof(file), s_tracks[idx].name) < 0)
            file[0] = '\0';
    }
    state_unlock();

    const char *mode_str = mode == 1 ? "single" : (mode == 2 ? "shuffle" : "order");
    int n = snprintf(buf, size,
                     "{\"playing\":%s,\"file\":\"%s\",\"pos\":%u,\"dur\":%u,\"vol\":%u,\"mode\":\"%s\"}",
                     playing ? "true" : "false", file,
                     (unsigned int)(pos_ms / 1000),
                     (unsigned int)(dur_ms / 1000),
                     (unsigned int)vol, mode_str);
    if (n < 0 || (size_t)n >= size)
        return -1;
    return n;
}
