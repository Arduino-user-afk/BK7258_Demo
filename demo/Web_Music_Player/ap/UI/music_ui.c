/*
 * OLED 音乐显示：
 *   - 顶部 16px：歌曲名，短名居中，长名循环横向滚动；
 *   - 下方 48px：32 段柱状频谱，每段宽 2px、间隔 2px；
 *   - 中文优先使用内置 16x16 常用黑体字库，缺失字符再查 SD 卡 /sd0/fonts/chinese-16.bin；
 *   - 英文字符使用 OLED 自带的 8x16 字模。
 */
#include "music_ui.h"
#include "audio_player.h"
#include "font_cn.h"
#include "oled.h"
#include "spectrum.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <os/os.h>
#include <components/log.h>

#define TAG "music_ui"
#define TITLE_MAX_PX 1024       // 歌名预渲染最大宽度，约 64 个汉字
#define TITLE_BYTES (TITLE_MAX_PX / 8)
#define TITLE_SCROLL_MS 90      // 长歌名每 90ms 滚动 1px
#define SPECTRUM_PERIOD_MS 60   // 频谱刷新周期 60ms
#define BAR_WIDTH 2
#define BAR_STEP 4
#define BAR_MAX_H 44            // 频谱区域 y=20..63

extern uint8_t OLED_DisplayBuf[8][128];

static uint8_t s_title_bits[16][TITLE_BYTES];
static int s_title_width;
static int s_scroll;
static char s_cur_name[128];   // UTF-8 歌名，留足中文 3 字节/字空间
static beken_thread_t s_ui_task;

static uint8_t s_bar_h[SPECTRUM_BARS];      // 当前柱高（像素）
static uint8_t s_peak_h[SPECTRUM_BARS];     // 顶部峰值点高度
static uint8_t s_dot_h[SPECTRUM_BARS];      // 上升粒子起始高度
static uint8_t s_dot_ticks[SPECTRUM_BARS];  // 上升粒子剩余帧数

static uint32_t utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;

    if (p[0] < 0x80) {
        *pp += 1;
        return p[0];
    }
    if ((p[0] & 0xE0) == 0xC0 && p[1]) {
        *pp += 2;
        return ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        *pp += 3;
        return ((uint32_t)(p[0] & 0x0F) << 12) |
               ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
    }
    if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        *pp += 4;
        return ((uint32_t)(p[0] & 0x07) << 18) |
               ((uint32_t)(p[1] & 0x3F) << 12) |
               ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
    }
    *pp += 1;
    return 0;
}

static void title_set_pixel(int x, int y)
{
    if (x < 0 || x >= TITLE_MAX_PX || y < 0 || y >= 16)
        return;
    s_title_bits[y][x / 8] |= (uint8_t)(1u << (7 - (x % 8)));
}

static void title_draw_ascii(int pen, unsigned char c)
{
    if (c < ' ' || c > '~')
        c = '?';
    const uint8_t *glyph = OLED_F8x16[c - ' '];

    // OLED_F8x16 按列存放：前 8 字节是上半页，后 8 字节是下半页
    for (int x = 0; x < 8; x++) {
        for (int y = 0; y < 16; y++) {
            uint8_t bits = (y < 8) ? glyph[x] : glyph[8 + x];
            if (bits & (1u << (y % 8)))
                title_set_pixel(pen + x, y);
        }
    }
}

static void title_draw_cn(int pen, uint32_t cp)
{
    uint8_t cell[32];

    if (!font_cn_get_glyph(cp, cell)) {
        title_draw_ascii(pen + 3, '?');
        return;
    }
    // SD 字库为 16x16 点阵，每行 2 字节
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            if (cell[y * 2 + x / 8] & (1u << (7 - (x % 8))))
                title_set_pixel(pen + x, y);
        }
    }
}

/* 把文件名去掉 .mp3 后渲染到标题点阵缓冲区 */
static void title_render(const char *name)
{
    char text[128];
    int pen = 0;
    const char *p;

    memset(s_title_bits, 0, sizeof(s_title_bits));
    snprintf(text, sizeof(text), "%s", name);

    char *dot = strrchr(text, '.');
    if (dot && strcasecmp(dot, ".mp3") == 0)
        *dot = '\0';

    p = text;
    while (*p) {
        uint32_t cp = utf8_next(&p);

        if (cp < 0x20)
            continue;
        if (cp < 0x80) {
            if (pen + 8 > TITLE_MAX_PX)
                break;
            title_draw_ascii(pen, (unsigned char)cp);
            pen += 8;
        } else {
            if (pen + 16 > TITLE_MAX_PX)
                break;
            title_draw_cn(pen, cp);
            pen += 16;
        }
    }
    s_title_width = pen;
    s_scroll = 0;
}

static void draw_title(void)
{
    // 标题占第 0、1 页（y=0..15），每次重绘前两页都要清空
    memset(OLED_DisplayBuf[0], 0, 128);
    memset(OLED_DisplayBuf[1], 0, 128);
    if (s_title_width <= 0)
        return;

    int start_x = s_title_width <= 128 ? (128 - s_title_width) / 2 : 0;
    int span = s_title_width + 16;   // 滚动时歌名之间留 16px 空白

    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 128; x++) {
            int sx;
            if (s_title_width <= 128) {
                sx = x - start_x;
                if (sx < 0 || sx >= s_title_width)
                    continue;
            } else {
                sx = (s_scroll + x) % span;
                if (sx >= s_title_width)
                    continue;
            }
            if (s_title_bits[y][sx / 8] & (1u << (7 - (sx % 8))))
                OLED_DisplayBuf[y / 8][x] |= (uint8_t)(1u << (y % 8));
        }
    }
}

static void spec_set_pixel(int x, int y)
{
    if (x < 0 || x >= 128 || y < 20 || y >= 64)
        return;
    OLED_DisplayBuf[y / 8][x] |= (uint8_t)(1u << (y % 8));
}

static void draw_spectrum(void)
{
    uint8_t bars[SPECTRUM_BARS];

    // 清空第 2~7 页（y=16..63），频谱从 y=20 开始画
    memset(&OLED_DisplayBuf[2][0], 0, 6 * 128);
    spectrum_snapshot(bars);

    for (int i = 0; i < SPECTRUM_BARS; i++) {
        int target = (int)bars[i] * BAR_MAX_H / 100;
        int prev = s_bar_h[i];
        int h = prev;

        if (target > h)
            h = (h + target * 2 + 2) / 3;      // 上升平滑，避免柱体跳变
        else if (h > target + 8)
            h -= 8;                            // 回落快一些
        else
            h = target;
        if (h > BAR_MAX_H)
            h = BAR_MAX_H;
        s_bar_h[i] = (uint8_t)h;

        // 峰值点：跟随柱顶，随后每帧下落 3px
        if (h > s_peak_h[i])
            s_peak_h[i] = (uint8_t)h;
        else if (s_peak_h[i] > 3)
            s_peak_h[i] -= 3;
        else
            s_peak_h[i] = 0;

        // 柱体快速上升时生成一个向上飞出的粒子，参考工程顶部跳动效果
        if (s_dot_ticks[i])
            s_dot_ticks[i]--;
        else if (h > prev + 9 && (i % 2 == 0 || h > prev + 18)) {
            s_dot_h[i] = (uint8_t)h;
            s_dot_ticks[i] = 8;
        }

        int x = i * BAR_STEP;
        for (int y = 63; y > 63 - h; y--) {
            for (int dx = 0; dx < BAR_WIDTH; dx++)
                spec_set_pixel(x + dx, y);
        }

        // 顶部 2px 峰值帽
        if (s_peak_h[i] > 3) {
            int py = 63 - s_peak_h[i] - 2;
            if (py < 20)
                py = 20;
            for (int dy = 0; dy < 2; dy++) {
                for (int dx = 0; dx < BAR_WIDTH; dx++)
                    spec_set_pixel(x + dx, py + dy);
            }
        }

        // 2x2 上升粒子点：从柱顶向上飞，最多升到频谱区顶部
        if (s_dot_ticks[i]) {
            int age = 8 - s_dot_ticks[i];
            int px = x + ((i % 2) ? 1 : -1) * (age / 2);
            int py = 63 - s_dot_h[i] - 4 - age * 3;
            if (px < 0)
                px = 0;
            if (px > 125)
                px = 125;
            if (py < 20)
                py = 20;
            for (int dy = 0; dy < 2; dy++) {
                for (int dx = 0; dx < 2; dx++)
                    spec_set_pixel(px + dx, py + dy);
            }
        }
    }
}

static void music_ui_task(void *arg)
{
    uint32_t last_scroll = 0;
    uint32_t last_spec = 0;
    bool title_dirty = true;

    (void)arg;
    snprintf(s_cur_name, sizeof(s_cur_name), "%s", "音乐播放器");
    title_render(s_cur_name);

    while (1) {
        char name[128];
        uint32_t now = rtos_get_time();

        if (audio_player_get_current(name, sizeof(name))) {
            if (strcmp(name, s_cur_name) != 0) {
                snprintf(s_cur_name, sizeof(s_cur_name), "%s", name);
                title_render(s_cur_name);
                title_dirty = true;
            }
        } else if (s_cur_name[0] != '\0') {
            s_cur_name[0] = '\0';
            title_render("音乐播放器");
            title_dirty = true;
        }

        spectrum_update();

        if (title_dirty || (s_title_width > 128 && (uint32_t)(now - last_scroll) >= TITLE_SCROLL_MS)) {
            if (s_title_width > 128 && !title_dirty) {
                int span = s_title_width + 16;
                s_scroll = (s_scroll + 1) % span;
            }
            draw_title();
            OLED_UpdateArea(0, 0, 128, 16);
            last_scroll = now;
            title_dirty = false;
        }

        if ((uint32_t)(now - last_spec) >= SPECTRUM_PERIOD_MS) {
            draw_spectrum();
            OLED_UpdateArea(0, 16, 128, 48);
            last_spec = now;
        }

        rtos_delay_milliseconds(20);
    }
}

void music_ui_init(void)
{
    if (OLED_Init() != BK_OK) {
        BK_LOGW(TAG, "OLED init failed\r\n");
        return;
    }
    OLED_Clear();
    OLED_Update();
    BK_LOGI(TAG, "OLED init ok, start ui task\r\n");

    // UI 任务优先级低于音频任务，避免 OLED/FFT 刷新抢占解码导致播放卡顿或变速
    rtos_create_thread(&s_ui_task, BEKEN_DEFAULT_WORKER_PRIORITY - 2, "music_ui",
                       (beken_thread_function_t)music_ui_task, 6144, NULL);
}
