/*
 * 语音文本匹配：
 *   1. 用 pinyin_table 把 UTF-8 汉字转成不带声调的拼音音节；
 *   2. 词条表记录命令词、对应动作和语音回复文件编号；
 *   3. 只要识别文本里连续出现某个命令词的拼音，就触发对应动作和语音；
 *   4. 同音字共用同一个拼音，因此“前进”“钱进”“向前进发”“向前迈进”都能触发前进；
 *   5. 同一位置有多个词条命中时取音节最长的词条，保证“快速前进”优先于“前进”。
 */
#include "text_match.h"

#include <stddef.h>
#include <string.h>

#include "pinyin_table.h"

typedef struct {
    const char *word;   // 命令词/近义词，UTF-8
    uint8_t action;     // 命中后执行的动作编号，TEXT_MATCH_NONE 表示只回复语音
    uint16_t audio;     // 语音回复文件编号，0 表示不播放语音
} match_word_t;

/*
 * 命令词表：对应《语音指令对照表》。
 * 没有动作的词条 action 为 TEXT_MATCH_NONE，只播放语音回复；
 * 原有动作近义词保留，audio 为 0，不播放不相关的语音。
 */
static const match_word_t s_words[] = {
    // 语音指令对照表中的命令词
    {"开机", 0, 61},
    {"曼波", 0, 58},
    {"曼波在吗", 0, 60},
    {"立正", 2, 3},
    {"蹲下", 1, 2},
    {"趴下", 3, 4},
    {"前进", 4, 5},
    {"后退", 5, 6},
    {"睡觉", 0, 1},
    {"左转", 6, 23},
    {"右转", 7, 24},
    {"摇摆", 8, 9},
    {"摇摆加速", 8, 63},
    {"摇尾巴", 2, 12},
    {"向前跳", 4, 13},
    {"向后跳", 5, 14},
    {"打招呼", 2, 15},
    {"招手", 9, 0},
    {"招招手", 9, 0},
    {"挥挥手", 9, 0},
    {"伸懒腰", TEXT_MATCH_NONE, 16},
    {"抬腿", TEXT_MATCH_NONE, 17},
    {"叫", 2, 18},
    {"撅屁股", TEXT_MATCH_NONE, 45},
    {"跳舞", 8, 19},
    {"俯卧撑", 0, 20},
    {"自由活动", 8, 21},
    {"快速前进", 4, 43},
    {"快速后退", 5, 22},
    {"快速左转", 6, 23},
    {"快速右转", 7, 24},
    {"起床", 0, 25},
    {"休息", 0, 26},
    {"摸摸头", 0, 27},
    {"抬头", 0, 28},
    {"抬屁股", 0, 29},
    {"快速摇摆", 8, 30},
    {"你喜欢我吗", 2, 32},
    {"扭一扭", 8, 31},
    {"唱首不再曼波", 2, 33},
    {"唱首风哈语", 2, 34},
    {"唱首哈风车", 2, 35},
    {"唱首蓝莲哈", 2, 36},
    {"唱首有哈不可", 2, 37},
    {"唱首天路", 2, 38},
    {"唱首欢乐哈基米", 2, 39},
    {"唱首若水三哈", 2, 40},
    {"唱首曼波之爱", 2, 41},
    {"退下吧", 0, 42},

    // 兼容原有的动作近义词，不触发语音回复
    {"放松", 0, 0},
    {"坐下", 1, 0},
    {"坐着", 1, 0},
    {"坐好", 1, 0},
    {"站立", 2, 0},
    {"起立", 2, 0},
    {"站起", 2, 0},
    {"站好", 2, 0},
    {"趴着", 3, 0},
    {"趴好", 3, 0},
    {"向前", 4, 0},
    {"往前", 4, 0},
    {"前行", 4, 0},
    {"迈进", 4, 0},
    {"迈步", 4, 0},
    {"行走", 4, 0},
    {"退后", 5, 0},
    {"向后", 5, 0},
    {"往后", 5, 0},
    {"向左", 6, 0},
    {"往左", 6, 0},
    {"左拐", 6, 0},
    {"向右", 7, 0},
    {"往右", 7, 0},
    {"右拐", 7, 0},
    {"摇晃", 8, 0},
    {"摇一摇", 8, 0},
    {"摇动", 8, 0},

    // 停止动作，不播放语音
    {"停止", TEXT_MATCH_STOP, 0},
    {"停下", TEXT_MATCH_STOP, 0},
    {"停住", TEXT_MATCH_STOP, 0},
    {"停一下", TEXT_MATCH_STOP, 0},
    {"停一停", TEXT_MATCH_STOP, 0},
    {"别动", TEXT_MATCH_STOP, 0},
    {"不要动", TEXT_MATCH_STOP, 0},
};

enum {
    MAX_TEXT_SYL = 128,   // 一句话最多转换 128 个音节，足够覆盖 256 字节文本
    MAX_WORD_SYL = 12,    // 单个命令词最多 12 个音节
};

/* 解码一个 UTF-8 字符，成功返回 Unicode 码点，失败返回 0；ASCII 返回 0 当分隔符 */
static uint32_t utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    uint32_t code;

    if (p[0] < 0x80) {
        *pp += 1;
        return 0;
    }
    if ((p[0] & 0xE0) == 0xC0 && p[1]) {
        code = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        *pp += 2;
        return code;
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        code = ((uint32_t)(p[0] & 0x0F) << 12) |
               ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        *pp += 3;
        return code;
    }
    if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        code = ((uint32_t)(p[0] & 0x07) << 18) |
               ((uint32_t)(p[1] & 0x3F) << 12) |
               ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        *pp += 4;
        return code;
    }
    *pp += 1;
    return 0;
}

/* 把 UTF-8 文本转成音节序列，非汉字/未知字直接跳过 */
static size_t text_to_syllables(const char *text, const char **out, size_t max)
{
    const char *p = text;
    size_t n = 0;

    while (*p && n < max) {
        uint32_t code = utf8_next(&p);
        const char *syl = code ? pinyin_lookup_char(code) : NULL;

        if (syl)
            out[n++] = syl;
    }
    return n;
}

/* 把命令词转成音节序列，含未知字时返回 0 */
static size_t word_to_syllables(const char *word, const char **out, size_t max)
{
    const char *p = word;
    size_t n = 0;

    while (*p) {
        uint32_t code = utf8_next(&p);
        const char *syl = code ? pinyin_lookup_char(code) : NULL;

        if (!syl || n >= max)
            return 0;
        out[n++] = syl;
    }
    return n;
}

bool text_match_find(const char *text, uint8_t *action, uint16_t *audio, const char **keyword)
{
    const char *toks[MAX_TEXT_SYL];
    const char *keys[MAX_WORD_SYL];
    const match_word_t *best = NULL;
    size_t best_len = 0;
    size_t n;
    size_t count;
    size_t i;
    size_t w;

    if (!text || text[0] == '\0')
        return false;

    n = text_to_syllables(text, toks, MAX_TEXT_SYL);
    if (n == 0)
        return false;

    count = sizeof(s_words) / sizeof(s_words[0]);
    for (i = 0; i < n; i++) {
        for (w = 0; w < count; w++) {
            size_t klen = word_to_syllables(s_words[w].word, keys, MAX_WORD_SYL);
            size_t k;

            // 只保留最长匹配，避免“摇摆”抢先命中“摇摆加速”
            if (klen == 0 || klen <= best_len || i + klen > n)
                continue;
            for (k = 0; k < klen; k++) {
                if (strcmp(toks[i + k], keys[k]) != 0)
                    break;
            }
            if (k == klen) {
                best = &s_words[w];
                best_len = klen;
            }
        }
    }

    if (!best)
        return false;
    if (action)
        *action = best->action;
    if (audio)
        *audio = best->audio;
    if (keyword)
        *keyword = best->word;
    return true;
}
