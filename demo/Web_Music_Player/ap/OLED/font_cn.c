/*
 * 中文字形查询：
 *   1. 优先使用内置 GB2312 一级常用汉字 16x16 点阵，不依赖 SD 卡；
 *   2. 内置字库没有的字符再查 SD 卡 /sd0/fonts/chinese-16.bin（CJK1 格式，2bpp）。
 */
#include "font_cn.h"

#include <string.h>
#include <os/os.h>
#include <os/mem.h>
#include <components/log.h>
#include "bk_posix.h"
#include "sd_card_spi.h"

#define TAG "font_cn"

extern const uint16_t font_cn_cp[];
extern const uint8_t font_cn_bitmap[][32];
extern const uint32_t font_cn_count;
#define FONT_PATH "/sd0/fonts/chinese-16.bin"
#define ENTRY_SIZE 13
#define FONT_MAX_SIZE (6 * 1024 * 1024)

static uint8_t *s_font_data;   // 整个 CJK1 字库文件，放在 PSRAM
static uint32_t s_font_size;
static uint32_t s_count;
static uint32_t s_bitmap_base;
static bool s_font_failed;     // 打开/校验失败后不再反复读 SD

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool sd_font_open(void)
{
    uint8_t hdr[8];
    uint8_t *buf;
    int fd;
    ssize_t n;

    if (s_font_data)
        return true;
    if (s_font_failed)
        return false;

    sd_bus_lock();
    fd = open(FONT_PATH, O_RDONLY);
    if (fd < 0) {
        sd_bus_unlock();
        s_font_failed = true;
        BK_LOGE(TAG, "open %s failed\r\n", FONT_PATH);
        return false;
    }
    off_t size = lseek(fd, 0, SEEK_END);
    if (size < (off_t)(8 + ENTRY_SIZE) || size > FONT_MAX_SIZE) {
        close(fd);
        sd_bus_unlock();
        s_font_failed = true;
        BK_LOGE(TAG, "invalid SD font size %d\r\n", (int)size);
        return false;
    }
    lseek(fd, 0, SEEK_SET);
    n = read(fd, hdr, sizeof(hdr));
    if (n != (ssize_t)sizeof(hdr) || memcmp(hdr, "CJK1", 4) != 0) {
        close(fd);
        sd_bus_unlock();
        s_font_failed = true;
        BK_LOGE(TAG, "SD font header invalid\r\n");
        return false;
    }

    uint32_t count = read_le32(hdr + 4);
    if (count == 0 || count > ((uint32_t)size - 8) / ENTRY_SIZE) {
        close(fd);
        sd_bus_unlock();
        s_font_failed = true;
        BK_LOGE(TAG, "SD font count invalid: %u\r\n", (unsigned int)count);
        return false;
    }

    buf = (uint8_t *)psram_malloc((size_t)size);
    if (!buf) {
        close(fd);
        sd_bus_unlock();
        s_font_failed = true;
        BK_LOGE(TAG, "SD font PSRAM alloc %d failed\r\n", (int)size);
        return false;
    }

    lseek(fd, 0, SEEK_SET);
    uint32_t done = 0;
    while (done < (uint32_t)size) {
        n = read(fd, buf + done, (uint32_t)size - done);
        if (n <= 0)
            break;
        done += (uint32_t)n;
    }
    close(fd);
    sd_bus_unlock();

    if (done != (uint32_t)size) {
        psram_free(buf);
        s_font_failed = true;
        BK_LOGE(TAG, "SD font read incomplete %u/%u\r\n", (unsigned)done, (unsigned)size);
        return false;
    }

    // 校验字形表按 codepoint 升序且位图偏移在文件内
    uint32_t base = 8 + count * ENTRY_SIZE;
    uint32_t bitmap_size = (uint32_t)size - base;
    uint32_t prev = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = buf + 8 + i * ENTRY_SIZE;
        uint32_t cp = read_le32(e);
        uint32_t off = read_le32(e + 4);
        uint8_t w = e[9];
        uint8_t h = e[10];
        uint32_t bytes = ((uint32_t)w * h + 3) / 4;

        if (cp <= prev || cp > 0x10FFFF || off > bitmap_size || bytes > bitmap_size - off) {
            psram_free(buf);
            s_font_failed = true;
            BK_LOGE(TAG, "SD font entry %u invalid\r\n", (unsigned)i);
            return false;
        }
        prev = cp;
    }

    s_font_data = buf;
    s_font_size = (uint32_t)size;
    s_count = count;
    s_bitmap_base = base;
    BK_LOGI(TAG, "SD font loaded: %u glyphs, %u bytes\r\n",
            (unsigned int)s_count, (unsigned int)s_font_size);
    return true;
}

/*
 * 从内存字库读取一个字形并转成 16x16 单色点阵。
 * 字库条目：cp(4) + 位图偏移(4) + adv(1) + w(1) + h(1) + ofs_x(1) + ofs_y(1)。
 */
static bool sd_font_glyph(uint32_t cp, uint8_t out[32])
{
    uint32_t low = 0;
    uint32_t high;
    const uint8_t *entry = NULL;

    if (!sd_font_open())
        return false;

    high = s_count;
    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        const uint8_t *e = s_font_data + 8 + mid * ENTRY_SIZE;
        uint32_t val = read_le32(e);

        if (val == cp) {
            entry = e;
            break;
        }
        if (val < cp)
            low = mid + 1;
        else
            high = mid;
    }
    if (!entry)
        return false;

    uint32_t off = read_le32(entry + 4);
    uint8_t w = entry[9];
    uint8_t h = entry[10];
    int8_t ox = (int8_t)entry[11];
    int8_t oy = (int8_t)entry[12];
    uint32_t bytes = ((uint32_t)w * h + 3) / 4;

    if (w == 0 || h == 0 || w > 16 || h > 16 || bytes == 0)
        return false;
    if (off > s_font_size - s_bitmap_base || bytes > s_font_size - s_bitmap_base - off)
        return false;

    const uint8_t *bitmap = s_font_data + s_bitmap_base + off;
    memset(out, 0, 32);
    int top = 14 - (int)h - (int)oy;
    for (uint32_t y = 0; y < h; y++) {
        int yy = top + (int)y;
        if (yy < 0 || yy >= 16)
            continue;
        for (uint32_t x = 0; x < w; x++) {
            uint32_t idx = y * w + x;
            uint8_t alpha = (bitmap[idx / 4] >> (6 - 2 * (idx % 4))) & 0x3;
            int xx = (int)ox + (int)x;

            if (alpha && xx >= 0 && xx < 16)
                out[yy * 2 + xx / 8] |= (uint8_t)(1u << (7 - (xx % 8)));
        }
    }
    return true;
}

static bool builtin_glyph(uint32_t cp, uint8_t out[32])
{
    uint32_t low = 0;
    uint32_t high = font_cn_count;

    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        uint32_t val = font_cn_cp[mid];

        if (val == cp) {
            memcpy(out, font_cn_bitmap[mid], 32);
            return true;
        }
        if (val < cp)
            low = mid + 1;
        else
            high = mid;
    }
    return false;
}

bool font_cn_get_glyph(uint32_t cp, uint8_t out[32])
{
    if (cp < 0x80 || cp > 0xffff || !out)
        return false;
    if (builtin_glyph(cp, out))
        return true;
    return sd_font_glyph(cp, out);
}
