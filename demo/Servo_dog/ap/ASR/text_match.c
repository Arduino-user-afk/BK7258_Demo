/*
 * ASR 识别文本匹配。
 * 词条表放在本文件顶部，后续增加控制词只需追加表项：
 *   word：UTF-8 词条；initials：对应拼音首字母；action：动作编号。
 *
 * 匹配时先把识别文本转成 GB2312 并分词，支持：
 *   1. 词条原文连续匹配（最可靠）；
 *   2. 词条中间夹 1 个字（如“蹲一下”匹配“蹲下”）；
 *   3. 同位置字或拼音首字母匹配（如“跑下”匹配“趴下”）；
 *   4. 连续拼音首字母匹配（兼容同音字误识别）；
 *   5. 上面都未命中时，用整音节拼音做编辑距离模糊匹配（如“比例”匹配“起立”、“li灯”匹配“立正”）；
 *   长文本出现多个命令时取位置最靠后的匹配。
 */
#include "text_match.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>

#include "conv_utf8_pub.h"
#include "pinyin_table.h"

typedef struct {
    const char *word;       // 匹配词条，UTF-8
    const char *initials;   // 词条拼音首字母
    uint8_t action;         // 命中后执行的动作编号
} match_word_t;

/* 当前词条表，按动作编号对应 ServoDog_config.c 中的动作函数 */
static const match_word_t s_words[] = {
    {"立正", "lz", 2},      // 站立
    {"起立", "ql", 2},      // 站立
    {"蹲下", "dx", 1},      // 坐下
    {"趴下", "px", 3},      // 趴下
    {"前进", "qj", 4},      // 前进
    {"后退", "ht", 5},      // 后退
    {"左转", "zz", 6},      // 左转
    {"右转", "yz", 7},      // 右转
};

/* GB2312 一级汉字按拼音排序，用码位边界判断拼音首字母 */
static const char s_initial_chars[] = "abcdefghjklmnopqrstwxyz";
static const uint16_t s_initial_bounds[] = {// 拼音首字母边界
    0xB0A1, 0xB0C5, 0xB2C1, 0xB4EE, 0xB6EA, 0xB7A2, 0xB8C1, 0xB9FE,
    0xBBF7, 0xBFA6, 0xC0AC, 0xC2E8, 0xC4C3, 0xC5B6, 0xC5BE, 0xC6DA,
    0xC8BB, 0xC8F6, 0xCBFA, 0xCDDA, 0xCEF4, 0xD1B9, 0xD4D1, 0xD7FA,
};

enum {
    TEXT_BUF_SIZE = 192,    // 识别文本 GB2312 缓冲，足够容纳 160 字节 UTF-8 文本
    WORD_BUF_SIZE = 32,     // 单个词条 GB2312 缓冲
    TOK_MAX = 128,          // 识别文本分词上限
    WORD_TOK_MAX = 4,       // 单个词条最多 4 个字
    PY_BUF_SIZE = 384,      // 识别文本整音节拼音缓冲
    PY_WORD_MAX = 16,       // 单个词条拼音最大长度（含模糊窗口）
};

typedef struct {
    char b[2];              // GB2312 双字节或 ASCII 单字节
    uint8_t len;            // 1=ASCII，2=汉字
    char initial;           // 拼音首字母或 ASCII 首字母
} text_tok_t;

/* 根据 GB2312 双字节码返回拼音首字母，非一级汉字返回 '?' */
static char gb_initial(uint8_t hi, uint8_t lo)
{
    uint16_t code = ((uint16_t)hi << 8) | lo;
    uint8_t i;

    if (code < s_initial_bounds[0] || code >= s_initial_bounds[23])
        return '?';

    for (i = 0; i < 23; i++) {
        if (code < s_initial_bounds[i + 1])
            return s_initial_chars[i];
    }
    return '?';
}

/*
 * 把 UTF-8 文本转为 GB2312，并去掉空格、标点等非汉字字符。
 * 只保留一级汉字和 ASCII 字母数字，避免标点影响词条和首字母连续性。
 */
static void text_to_gb(const char *src, char *out, size_t out_size)
{
    char tmp[TEXT_BUF_SIZE];
    size_t n = 0;
    size_t i = 0;

    if (!src || !out || out_size == 0)
        return;

    out[0] = '\0';
    strncpy(tmp, src, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';

    if (!Utf8ToGb2312(tmp))
        return;

    while (tmp[i] != '\0' && n + 1 < out_size) {
        uint8_t c = (uint8_t)tmp[i];

        if (c >= 0xA1) {
            uint8_t lo = (uint8_t)tmp[i + 1];

            if (lo == '\0')
                break;
            // 只保留 GB2312 一级汉字，跳过全角标点和符号
            if (c >= 0xB0 && c <= 0xF7 && lo >= 0xA1 && lo <= 0xFE) {
                if (n + 2 >= out_size)
                    break;
                out[n++] = (char)c;
                out[n++] = (char)lo;
            }
            i += 2;
        } else {
            if (isalnum(c)) {
                out[n++] = (char)tolower(c);
            }
            i++;
        }
    }
    out[n] = '\0';
}

/* 把 GB2312 文本切成字/字母 token，并记录每个 token 的拼音首字母 */
static size_t text_tokenize(const char *gb, text_tok_t *out, size_t max)
{
    size_t i = 0;
    size_t n = 0;

    while (gb[i] != '\0' && n < max) {
        uint8_t c = (uint8_t)gb[i];

        if (c >= 0xB0) {
            if (gb[i + 1] == '\0')
                break;
            out[n].b[0] = gb[i];
            out[n].b[1] = gb[i + 1];
            out[n].len = 2;
            out[n].initial = gb_initial(c, (uint8_t)gb[i + 1]);
            i += 2;
        } else {
            out[n].b[0] = gb[i];
            out[n].len = 1;
            out[n].initial = (char)tolower((unsigned char)gb[i]);
            i++;
        }
        n++;
    }
    return n;
}

static bool tok_same(const text_tok_t *a, const text_tok_t *b)
{
    if (a->len != b->len || a->b[0] != b->b[0])
        return false;
    return a->len == 1 || a->b[1] == b->b[1];
}

static bool tok_initial_same(const text_tok_t *a, const text_tok_t *b)
{
    return a->initial == b->initial;
}

typedef struct {
    size_t pos;                     // 起始 token 下标，越大越靠后
    uint8_t score;                  // 同位置优先级：原文 > 夹字 > 同首字母 > 纯首字母
    const match_word_t *hit;
} match_best_t;

static void best_update(match_best_t *best, size_t pos, uint8_t score,
                        const match_word_t *hit)
{
    if (best->hit == NULL || pos > best->pos ||
        (pos == best->pos && score > best->score)) {
        best->pos = pos;
        best->score = score;
        best->hit = hit;
    }
}

static void match_keyword(const text_tok_t *toks, size_t n,
                          const text_tok_t *kw, size_t klen,
                          const match_word_t *word, match_best_t *best)
{
    bool has_initials = (strlen(word->initials) == klen);
    size_t i;
    size_t j;

    if (klen == 0 || klen > n)
        return;

    for (i = 0; i + klen <= n; i++) {
        bool exact = true;
        bool fuzzy = true;
        bool init_ok = has_initials;
        uint8_t exact_cnt = 0;

        for (j = 0; j < klen; j++) {
            if (tok_same(&toks[i + j], &kw[j]))
                exact_cnt++;
            else {
                exact = false;
                if (!tok_initial_same(&toks[i + j], &kw[j]))
                    fuzzy = false;
            }
            if (init_ok && toks[i + j].initial != word->initials[j])
                init_ok = false;
        }
        if (exact)
            best_update(best, i, 3, word);
        else if (fuzzy && exact_cnt > 0)
            best_update(best, i, 1, word);
        if (init_ok)
            best_update(best, i, 0, word);
    }

    // 允许词条中间夹 1 个字（如“蹲一下”匹配“蹲下”），但首字必须完全一致
    for (i = 0; i < n; i++) {
        size_t ti = i + 1;
        size_t ki = 1;
        uint8_t skips = 0;

        if (!tok_same(&toks[i], &kw[0]))
            continue;
        while (ki < klen && ti < n) {
            if (tok_same(&toks[ti], &kw[ki])) {
                ti++;
                ki++;
            } else if (skips < 1) {
                skips++;
                ti++;
            } else {
                break;
            }
        }
        if (ki == klen)
            best_update(best, i, 2, word);
    }
}

/* 把 token 序列拼成不带声调的拼音串，同时记录每个 token 在串中的起始位置 */
static size_t build_pinyin(const text_tok_t *toks, size_t n, char *out,
                           size_t out_size, uint16_t *offsets)
{
    size_t used = 0;
    size_t i;

    if (!out || out_size == 0)
        return 0;

    for (i = 0; i < n; i++) {
        const char *py;
        char ascii[2];
        size_t len;

        if (offsets)
            offsets[i] = (uint16_t)used;
        if (toks[i].len == 2) {
            py = pinyin_lookup_gb((uint8_t)toks[i].b[0], (uint8_t)toks[i].b[1]);
            len = py ? strlen(py) : 0;
        } else {
            ascii[0] = toks[i].initial;
            ascii[1] = '\0';
            py = ascii;
            len = 1;
        }

        if (py && len > 0) {
            if (used + len >= out_size)
                break;
            memcpy(out + used, py, len);
            used += len;
        }
    }
    out[used] = '\0';
    return used;
}

/* 计算两个拼音串的编辑距离，用于兼容 ASR 的同音/近音误识别 */
static uint8_t pinyin_distance(const char *a, size_t alen, const char *b, size_t blen)
{
    uint8_t prev[PY_WORD_MAX + 1];
    uint8_t cur[PY_WORD_MAX + 1];
    size_t i;
    size_t j;

    if (alen > PY_WORD_MAX || blen > PY_WORD_MAX)
        return 255;

    for (j = 0; j <= blen; j++)
        prev[j] = (uint8_t)j;
    for (i = 1; i <= alen; i++) {
        cur[0] = (uint8_t)i;
        for (j = 1; j <= blen; j++) {
            uint8_t cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            uint8_t del = (uint8_t)(prev[j] + 1);
            uint8_t ins = (uint8_t)(cur[j - 1] + 1);
            uint8_t sub = (uint8_t)(prev[j - 1] + cost);
            uint8_t min = (del < ins) ? del : ins;

            cur[j] = (min < sub) ? min : sub;
        }
        memcpy(prev, cur, blen + 1);
    }
    return prev[blen];
}

bool text_match_find(const char *text, uint8_t *action, const char **keyword)
{
    char gb[TEXT_BUF_SIZE];
    char kw[WORD_BUF_SIZE];
    text_tok_t toks[TOK_MAX];
    text_tok_t kw_tok[WORD_TOK_MAX];
    match_best_t best = {0, 0, NULL};
    size_t n;
    size_t count = sizeof(s_words) / sizeof(s_words[0]);
    size_t i;

    if (!text || text[0] == '\0')
        return false;

    text_to_gb(text, gb, sizeof(gb));
    if (gb[0] == '\0')
        return false;

    n = text_tokenize(gb, toks, TOK_MAX);
    if (n == 0)
        return false;

    for (i = 0; i < count; i++) {
        size_t klen;

        text_to_gb(s_words[i].word, kw, sizeof(kw));
        klen = text_tokenize(kw, kw_tok, WORD_TOK_MAX);
        match_keyword(toks, n, kw_tok, klen, &s_words[i], &best);
    }

    // 字/首字母都没命中时，用整音节拼音做编辑距离模糊匹配
    if (best.hit == NULL) {
        char py[PY_BUF_SIZE];
        uint16_t offs[TOK_MAX];
        match_best_t py_best = {0, 0, NULL};
        uint8_t best_dist = 255;
        size_t py_len = build_pinyin(toks, n, py, sizeof(py), offs);

        for (i = 0; i < count && py_len > 0; i++) {
            char kpy[PY_WORD_MAX + 1];
            size_t klen;
            size_t klen_py;
            uint8_t max_dist;
            size_t ti;

            text_to_gb(s_words[i].word, kw, sizeof(kw));
            klen = text_tokenize(kw, kw_tok, WORD_TOK_MAX);
            klen_py = build_pinyin(kw_tok, klen, kpy, sizeof(kpy), NULL);
            if (klen_py == 0 || klen_py > PY_WORD_MAX)
                continue;

            // 短词最多容忍 1 个字母差异，长词最多 2 个，避免误触发
            max_dist = (klen_py <= 5) ? 1 : 2;
            for (ti = 0; ti < n; ti++) {
                size_t start = offs[ti];
                size_t wl_min = (klen_py > max_dist) ? klen_py - max_dist : 1;
                size_t wl_max = klen_py + max_dist;
                size_t wl;

                if (start >= py_len)
                    continue;
                for (wl = wl_min; wl <= wl_max; wl++) {
                    uint8_t d;

                    if (start + wl > py_len)
                        break;
                    d = pinyin_distance(kpy, klen_py, py + start, wl);
                    if (d <= max_dist &&
                        (py_best.hit == NULL || ti > py_best.pos ||
                         (ti == py_best.pos && d < best_dist))) {
                        best_dist = d;
                        py_best.pos = ti;
                        py_best.hit = &s_words[i];
                    }
                }
            }
        }
        if (py_best.hit != NULL)
            best = py_best;
    }

    if (best.hit == NULL)
        return false;

    if (action)
        *action = best.hit->action;
    if (keyword)
        *keyword = best.hit->word;
    return true;
}
