/*
 * NTP 时钟显示：
 *   1. NTP 同步任务等待 WiFi STA 获取 IP 后调用 ntp_sync_to_rtc()，之后每小时同步一次；
 *   2. 渲染任务在 Face_Mode=6 时每 50ms 更新一帧，数字按参考工程的方式纵向滚动；
 *   3. 顶部显示日期和星期，中间显示时分秒；每次连接成功后在底部显示 IP 5 秒再隐藏。
 */
#include "ntp_clock.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <components/log.h>
#include <os/os.h>

#include "OLED_Data.h"
#include "audio_player.h"
#include "dog_ctrl.h"
#include "emotion_config.h"
#include "oled.h"
#include "time/ntp.h"
#include "time/time.h"
#include "wifi_prov.h"

#define TAG "ntp_clock"

#define BIG_W       20      // 大数字宽度，像素
#define BIG_H       24      // 大数字高度，像素
#define SMALL_W     14      // 小数字宽度，像素
#define SMALL_H     16      // 小数字高度，像素
#define FACE_IDLE_TIMEOUT_MS 300000U

// 时间整体水平居中：大数字 4 位 + 冒号 + 小数字 2 位，左右各留 2px 左右边距
static const uint8_t s_big_x[4] = {2, 24, 52, 74};     // 时十位、时个位、分十位、分个位
static const uint8_t s_small_x[2] = {96, 113};         // 秒十位、秒个位
static const uint8_t s_colon_x = 46;
static const uint8_t s_time_y = 24;                    // 与顶部日期留 8px 间距
static const uint8_t s_second_y = 32;                  // 小数字与大数字底部对齐

static uint16_t s_off[6];      // 6 位数字当前滚动偏移，单位像素
static char s_date[24];        // 上次显示的日期，避免重复刷 I2C
static char s_ip_shown[24];    // 当前屏幕上的 IP 行，空字符串表示已隐藏
static char s_last_ip[24];     // 上次连接成功的 IP，用于判断 IP 是否变化
static uint32_t s_ip_until;    // IP 显示截止时间，单位 ms
static volatile uint8_t s_synced;   // 1 表示已成功同步过 NTP
static uint8_t s_active;       // 1 表示当前处于时钟显示模式
static uint8_t s_snap;         // 1 表示下一次绘制直接对齐，不播放滚动动画
static uint8_t s_ip_visible;   // 1 表示当前处于 IP 显示的 5s 窗口内
static uint8_t s_was_connected; // 上一次绘制时的 STA 连接状态
static uint32_t s_last_chime_key = UINT32_MAX;
static uint32_t s_last_hour_key = UINT32_MAX;

/* 各位数字允许的最大值：时十位 2、时个位 0 点时为 3、分十位和秒十位 5、其余 9 */
static uint8_t digit_max(uint8_t pos, uint8_t hour)
{
    if (pos == 0)
        return 2;
    if (pos == 1)
        return (hour == 0) ? 3 : 9;
    if (pos == 2 || pos == 4)
        return 5;
    return 9;
}

static uint32_t clock_hour_key(const struct tm *tm)
{
    return (((uint32_t)(tm->tm_year + 1900) * 12U + (uint32_t)tm->tm_mon) * 31U +
            (uint32_t)tm->tm_mday) * 24U + (uint32_t)tm->tm_hour;
}

/*
 * 按小时键去重报时。任务可能因 NTP、WiFi 或其他调度延迟错过整点前几秒，
 * 只要观察到时钟进入新小时，就在这一小时内补发一次，避免静默漏报。
 */
static void hourly_chime_check(void)
{
    struct tm tm = {0};
    uint32_t key;
    bool due = false;

    if (!s_synced || !wifi_prov_is_connected(NULL, 0) || datetime_get(&tm) != 0)
        return;

    key = clock_hour_key(&tm);
    if (s_last_hour_key == UINT32_MAX) {
        s_last_hour_key = key;
        // 首次校时若正好处于整点，仍然报这一小时。
        due = (tm.tm_min == 0);
    } else if (key != s_last_hour_key) {
        // 只响应时钟向前进入新小时，避免 NTP 回拨时重复报时。
        due = key > s_last_hour_key;
        s_last_hour_key = key;
    }

    if (tm.tm_min == 0 && key != s_last_chime_key)
        due = true;
    if (!due || key == s_last_chime_key)
        return;

    if (audio_player_play_hourly_chime((uint8_t)tm.tm_hour)) {
        s_last_chime_key = key;
        BK_LOGI(TAG, "hourly chime queued: %04d-%02d-%02d %02u:%02u:%02u\r\n",
                tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                (unsigned int)tm.tm_hour, (unsigned int)tm.tm_min,
                (unsigned int)tm.tm_sec);
    } else {
        BK_LOGW(TAG, "hourly chime queue failed: hour=%02u\r\n",
                (unsigned int)tm.tm_hour);
    }
}

/* 把 6 位数字的滚动偏移向目标位置推进一像素；时间跳变时先对齐到目标前一位 */
static void update_offsets(const uint8_t digits[6], uint8_t hour)
{
    for (uint8_t i = 0; i < 6; i++) {
        uint16_t h = (i < 4) ? BIG_H : SMALL_H;
        uint8_t max = digit_max(i, hour);
        uint16_t start = (digits[i] == 0) ? (uint16_t)max * h : (uint16_t)(digits[i] - 1) * h;
        uint16_t target = (digits[i] == 0) ? (uint16_t)(max + 1) * h : (uint16_t)digits[i] * h;

        if (s_snap) {
            s_off[i] = target;
            continue;
        }
        // 目标数字发生变化时，从目标前一位开始滚动，避免跨多个数字长时间滚动
        if (s_off[i] < start || s_off[i] > target)
            s_off[i] = start;
        if (s_off[i] < target)
            s_off[i]++;
    }
}

/* 从页式位图中取一个像素，位图按列优先、每 8 行为一页 */
static uint8_t bmp_pixel(const uint8_t *bmp, uint8_t w, uint16_t x, uint16_t y)
{
    return (bmp[(y / 8) * w + x] >> (y % 8)) & 0x01;
}

/* 绘制一个滚动数字窗口：从位图 offset 处截取 height 行，超过 end_line 时循环回顶部 */
static void draw_scroll_digit(uint8_t x, uint8_t y, const uint8_t *bmp, uint8_t w, uint8_t h,
                              uint16_t offset, uint16_t end_line)
{
    OLED_ClearArea(x, y, w, h);
    for (uint16_t row = 0; row < h; row++) {
        uint16_t src_y = offset + row;

        while (src_y > end_line)
            src_y -= (end_line + 1);
        for (uint16_t col = 0; col < w; col++) {
            if (bmp_pixel(bmp, w, col, src_y))
                OLED_DrawPoint(x + col, y + row);
        }
    }
}

/* 居中绘制一行 8x16 文本，并清掉该行旧内容 */
static void draw_text_line(uint8_t y, const char *text)
{
    uint8_t width = (uint8_t)(strlen(text) * 8);
    uint8_t x = (width < 128) ? (uint8_t)((128 - width) / 2) : 0;

    OLED_ClearArea(0, y, 128, 16);
    OLED_ShowString(x, y, text, OLED_8X16);
}

/* 日期下方用 6x8 小字体居中显示 IP，IP 较长时自动居中裁剪 */
static void draw_ip_line(const char *text)
{
    uint8_t width = (uint8_t)(strlen(text) * 6);
    uint8_t x = (width < 128) ? (uint8_t)((128 - width) / 2) : 0;

    OLED_ClearArea(0, 56, 128, 8);
    OLED_ShowString(x, 56, text, OLED_6X8);
}

static void format_date(const struct tm *tm, char *buf, size_t size)
{
    snprintf(buf, size, "%04d-%02d-%02d",
             tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday);
}

void ntp_clock_draw(void)
{
    struct tm tm;
    uint8_t digits[6];
    char date[24];
    char ip[24] = {0};
    char ip_line[32];
    int connected;
    bool first;
    bool date_changed;
    bool ip_changed;

    if (emotion_oled_ready() != BK_OK)
        return;
    if (audio_player_is_active())
        return;

    emotion_oled_lock();
    if (Face_Mode != 6) {
        s_active = 0;
        emotion_oled_unlock();
        return;
    }

    first = (s_active == 0);
    if (first) {
        OLED_Clear();
        s_active = 1;
        s_snap = 1;
        s_date[0] = '\0';
        s_ip_shown[0] = '\0';
        s_last_ip[0] = '\0';
        s_ip_visible = 0;
        s_was_connected = 0;
        s_ip_until = 0;
    }

    memset(&tm, 0, sizeof(tm));
    datetime_get(&tm);
    digits[0] = (uint8_t)(tm.tm_hour / 10);
    digits[1] = (uint8_t)(tm.tm_hour % 10);
    digits[2] = (uint8_t)(tm.tm_min / 10);
    digits[3] = (uint8_t)(tm.tm_min % 10);
    digits[4] = (uint8_t)(tm.tm_sec / 10);
    digits[5] = (uint8_t)(tm.tm_sec % 10);

    update_offsets(digits, (uint8_t)tm.tm_hour);
    s_snap = 0;

    for (uint8_t i = 0; i < 4; i++) {
        uint8_t max = digit_max(i, (uint8_t)tm.tm_hour);
        uint16_t end_line = (uint16_t)(max + 1) * BIG_H - 1;

        draw_scroll_digit(s_big_x[i], s_time_y, Scroll_Digit_BMP[0], BIG_W, BIG_H,
                          s_off[i], end_line);
    }
    for (uint8_t i = 0; i < 2; i++) {
        uint8_t max = digit_max((uint8_t)(i + 4), (uint8_t)tm.tm_hour);
        uint16_t end_line = (uint16_t)(max + 1) * SMALL_H - 1;

        draw_scroll_digit(s_small_x[i], s_second_y, Scroll_Digit_Small_BMP[0], SMALL_W, SMALL_H,
                          s_off[i + 4], end_line);
    }

    // 冒号每秒闪烁一次
    if (tm.tm_sec & 1)
        OLED_ShowImage(s_colon_x, s_time_y, 4, 24, Colon_BMP[0]);
    else
        OLED_ClearArea(s_colon_x, s_time_y, 4, 24);

    format_date(&tm, date, sizeof(date));
    connected = wifi_prov_is_connected(ip, sizeof(ip));

    // 每次连接成功或 IP 变化时显示 5s，之后自动隐藏
    if (connected) {
        if (!s_was_connected || strcmp(ip, s_last_ip) != 0) {
            snprintf(s_last_ip, sizeof(s_last_ip), "%s", ip);
            s_ip_until = rtos_get_time() + 5000;
            s_ip_visible = 1;
        }
        if (s_ip_visible && (int32_t)(rtos_get_time() - s_ip_until) >= 0)
            s_ip_visible = 0;
    } else {
        s_ip_visible = 0;
    }
    s_was_connected = (uint8_t)connected;

    if (s_ip_visible)
        snprintf(ip_line, sizeof(ip_line), "IP:%s", s_last_ip);
    else
        ip_line[0] = '\0';

    date_changed = (strcmp(date, s_date) != 0);
    ip_changed = (strcmp(ip_line, s_ip_shown) != 0);

    if (first || date_changed)
        draw_text_line(0, date);
    if (first || ip_changed)
        draw_ip_line(ip_line);

    if (first) {
        OLED_Update();
    } else {
        OLED_UpdateArea(0, s_time_y, 128, 24);   // 只刷时分秒区域，减少 I2C 占用
        if (date_changed)
            OLED_UpdateArea(0, 0, 128, 16);
        if (ip_changed)
            OLED_UpdateArea(0, 56, 128, 8);
    }

    snprintf(s_date, sizeof(s_date), "%s", date);
    snprintf(s_ip_shown, sizeof(s_ip_shown), "%s", ip_line);
    emotion_oled_unlock();
}

void ntp_clock_stop(void)
{
    if (emotion_oled_ready() != BK_OK)
        return;
    emotion_oled_lock();
    s_active = 0;
    emotion_oled_unlock();
}

/* 等待 WiFi 连接后同步 NTP，成功后每小时同步一次，避免 RTC 长时间漂移 */
static void ntp_sync_task(void *arg)
{
    uint32_t last_sync = 0;

    (void)arg;
    while (1) {
        if (wifi_prov_is_connected(NULL, 0)) {
            uint32_t now = rtos_get_time();

            if (!s_synced || (uint32_t)(now - last_sync) >= 3600000) {
                if (ntp_sync_to_rtc() > 0) {
                    s_synced = 1;
                    last_sync = rtos_get_time();
                    BK_LOGI(TAG, "ntp sync ok\r\n");
                } else {
                    BK_LOGW(TAG, "ntp sync failed, retry 5s\r\n");
                    rtos_delay_milliseconds(5000);   // 失败后等 5s 重试
                    continue;
                }
            }
        }

        // 放在 NTP 校时之后，首次联网校时落在整点时也不会错过报时。
        hourly_chime_check();
        rtos_delay_milliseconds(1000);   // 每秒检查一次连接和同步周期
    }
}

/* 时钟渲染任务：只在 Face_Mode=6 时绘制，避免覆盖表情界面 */
static void ntp_render_task(void *arg)
{
    (void)arg;
    while (1) {
        uint32_t now = rtos_get_time();

        if (Face_Mode != 6 && !dog_ctrl_action_active() &&
            (uint32_t)(now - dog_ctrl_last_activity_ms()) >= FACE_IDLE_TIMEOUT_MS) {
            Face_Mode = 6;
            BK_LOGI(TAG, "idle 5min, return to clock\r\n");
        }

        if (Face_Mode == 6 && !audio_player_is_active()) {
            ntp_clock_draw();
            rtos_delay_milliseconds(20);   // 约 50ms 一帧，兼顾滚动速度和 I2C 刷新耗时
        } else {
            if (s_active)
                ntp_clock_stop();
            rtos_delay_milliseconds(100);
        }
    }
}

void ntp_clock_init(void)
{
    bk_err_t ret;

    ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "ntp_clk",
                                   ntp_render_task, 4096, NULL);
    if (ret != BK_OK)
        BK_LOGE(TAG, "create render task failed, ret=%d\r\n", ret);

    ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "ntp_sync",
                                   ntp_sync_task, 4096, NULL);
    if (ret != BK_OK)
        BK_LOGE(TAG, "create sync task failed, ret=%d\r\n", ret);
}
