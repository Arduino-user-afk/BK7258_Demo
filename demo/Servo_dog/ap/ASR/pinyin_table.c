/*
 * GB2312 一级汉字（0xB0A1~0xD7F9）拼音分段表。
 * 一级汉字按拼音排序，同音字连续存放，因此只需记录每个拼音段的起始码位；
 * 由 pypinyin 生成，供 text_match 做整音节模糊匹配。
 */
#include "pinyin_table.h"

#include <stddef.h>

typedef struct {
    uint16_t code;      // GB2312 双字节码
    uint16_t syl;       // 音节索引
} pinyin_run_t;

static const char *const s_syllables[] = {
    "a", "ai", "an", "ang", "ao", "ba", "bai", "ban",
    "bang", "bao", "bo", "bei", "ben", "beng", "bi", "pi",
    "bian", "biao", "bie", "bin", "bing", "po", "bu", "ca",
    "cai", "can", "cang", "cao", "ce", "ceng", "cha", "chai",
    "chan", "chang", "zhang", "chao", "che", "chen", "cheng", "chi",
    "shi", "chong", "chou", "chu", "chuai", "chuan", "chuang", "chui",
    "chun", "chuo", "ci", "cong", "cou", "cu", "cuan", "cui",
    "cun", "cuo", "da", "dai", "dan", "dang", "dao", "de",
    "deng", "di", "dian", "diao", "die", "ding", "diu", "dong",
    "dou", "du", "duan", "dui", "dun", "duo", "e", "en",
    "er", "fa", "fan", "fang", "fei", "fen", "feng", "fu",
    "fou", "pu", "ga", "gai", "gan", "gang", "gao", "ge",
    "ha", "gei", "gen", "geng", "gong", "gou", "gu", "gua",
    "guai", "guan", "guang", "gui", "gun", "guo", "hai", "han",
    "hang", "hao", "he", "hei", "hen", "heng", "hong", "hou",
    "hu", "hua", "huai", "huan", "huang", "hui", "hun", "huo",
    "ji", "jia", "jian", "kan", "jiang", "jiao", "jue", "jie",
    "ju", "jin", "jing", "jiong", "jiu", "juan", "jun", "ka",
    "kai", "kang", "kao", "ke", "ken", "keng", "kong", "kou",
    "ku", "kua", "kuai", "kuan", "kuang", "kui", "kun", "kuo",
    "la", "lai", "lan", "lang", "lao", "lei", "le", "leng",
    "li", "lia", "lian", "liang", "liao", "lie", "lin", "ling",
    "liu", "long", "lou", "lu", "lv", "luan", "lve", "lun",
    "luo", "ma", "mai", "man", "mang", "mao", "me", "mei",
    "men", "meng", "mi", "mian", "miao", "mie", "min", "ming",
    "miu", "mo", "mou", "mu", "na", "nai", "nan", "nang",
    "nao", "ne", "nei", "nen", "neng", "ni", "nian", "niang",
    "niao", "nie", "nin", "ning", "niu", "nong", "nu", "nv",
    "nuan", "nve", "nuo", "o", "ou", "pa", "pai", "pan",
    "pang", "pao", "pei", "pen", "peng", "pian", "piao", "pie",
    "pin", "ping", "pou", "qi", "qia", "qian", "qiang", "qiao",
    "qie", "qin", "qing", "qiong", "qiu", "qu", "quan", "que",
    "qun", "ran", "rang", "rao", "re", "ren", "reng", "ri",
    "rong", "rou", "ru", "ruan", "rui", "run", "ruo", "sa",
    "sai", "san", "sang", "sao", "se", "sen", "seng", "sha",
    "shai", "shan", "shang", "shao", "she", "shen", "sheng", "shou",
    "shu", "shua", "shuai", "shuan", "shuang", "shui", "shun", "shuo",
    "si", "song", "sou", "su", "suan", "sui", "sun", "suo",
    "ta", "tai", "tan", "tang", "tao", "te", "teng", "ti",
    "tian", "tiao", "tie", "ting", "tong", "tou", "tu", "tuan",
    "tui", "tun", "tuo", "wa", "wai", "wan", "wang", "wei",
    "wen", "weng", "wo", "wu", "xi", "xia", "xian", "xiang",
    "xiao", "xue", "xie", "xin", "xing", "xiong", "xiu", "xu",
    "xuan", "xun", "ya", "yan", "yang", "yao", "ye", "yi",
    "yin", "ying", "yo", "yong", "you", "yu", "yuan", "yue",
    "yun", "za", "zai", "zan", "zang", "zao", "ze", "zei",
    "zen", "zeng", "zha", "zhai", "zhan", "zhao", "zhe", "zhen",
    "zheng", "zhi", "zhong", "zhou", "zhu", "zhua", "zhuai", "zhuan",
    "zhuang", "zhui", "zhun", "zhuo", "zuo", "zi", "zong", "zou",
    "zu", "zuan", "zui", "zun",
};

static const pinyin_run_t s_runs[] = {
    {0xB0A1, 0}, {0xB0A3, 1}, {0xB0B0, 2}, {0xB0B9, 3},
    {0xB0BC, 4}, {0xB0C5, 5}, {0xB0D7, 6}, {0xB0DF, 7},
    {0xB0EE, 8}, {0xB0FA, 9}, {0xB0FE, 10}, {0xB1A1, 9},
    {0xB1AD, 11}, {0xB1BC, 12}, {0xB1C0, 13}, {0xB1C6, 14},
    {0xB1D9, 15}, {0xB1DA, 14}, {0xB1DE, 16}, {0xB1EA, 17},
    {0xB1EE, 18}, {0xB1F2, 19}, {0xB1F8, 20}, {0xB2A3, 10},
    {0xB2B4, 21}, {0xB2B5, 10}, {0xB2B6, 22}, {0xB2B7, 10},
    {0xB2B8, 22}, {0xB2C1, 23}, {0xB2C2, 24}, {0xB2CD, 25},
    {0xB2D4, 26}, {0xB2D9, 27}, {0xB2DE, 28}, {0xB2E3, 29},
    {0xB2E5, 30}, {0xB2F0, 31}, {0xB2F3, 32}, {0xB2F4, 25},
    {0xB2F5, 32}, {0xB2FD, 33}, {0xB3A4, 34}, {0xB3A5, 33},
    {0xB3AC, 35}, {0xB3B5, 36}, {0xB3BB, 37}, {0xB3C5, 38},
    {0xB3D4, 39}, {0xB3D7, 40}, {0xB3D8, 39}, {0xB3E4, 41},
    {0xB3E9, 42}, {0xB3F5, 43}, {0xB4A7, 44}, {0xB4A8, 45},
    {0xB4AF, 46}, {0xB4B5, 47}, {0xB4BA, 48}, {0xB4C1, 49},
    {0xB4C3, 50}, {0xB4CF, 51}, {0xB4D5, 52}, {0xB4D6, 53},
    {0xB4DA, 54}, {0xB4DD, 55}, {0xB4E5, 56}, {0xB4E8, 57},
    {0xB4EE, 58}, {0xB4F4, 59}, {0xB5A2, 60}, {0xB5B1, 61},
    {0xB5B6, 62}, {0xB5C2, 63}, {0xB5C5, 64}, {0xB5CC, 65},
    {0xB5DF, 66}, {0xB5EF, 67}, {0xB5F8, 68}, {0xB6A1, 69},
    {0xB6AA, 70}, {0xB6AB, 71}, {0xB6B5, 72}, {0xB6BD, 73},
    {0xB6CB, 74}, {0xB6D1, 75}, {0xB6D5, 76}, {0xB6DE, 77},
    {0xB6EA, 78}, {0xB6F7, 79}, {0xB6F8, 80}, {0xB7A2, 81},
    {0xB7AA, 82}, {0xB7BB, 83}, {0xB7C6, 84}, {0xB7D2, 85},
    {0xB7E1, 86}, {0xB7F0, 87}, {0xB7F1, 88}, {0xB7F2, 87},
    {0xB8AC, 89}, {0xB8AD, 87}, {0xB8C1, 90}, {0xB8C3, 91},
    {0xB8C9, 92}, {0xB8D4, 93}, {0xB8DD, 94}, {0xB8E7, 95},
    {0xB8F2, 96}, {0xB8F3, 95}, {0xB8F8, 97}, {0xB8F9, 98},
    {0xB8FB, 99}, {0xB9A4, 100}, {0xB9B3, 101}, {0xB9BC, 102},
    {0xB9CE, 103}, {0xB9D4, 104}, {0xB9D7, 105}, {0xB9E2, 106},
    {0xB9E5, 107}, {0xB9F5, 108}, {0xB9F8, 109}, {0xB9FE, 96},
    {0xBAA1, 110}, {0xBAA8, 111}, {0xBABB, 112}, {0xBABE, 113},
    {0xBAC7, 114}, {0xBAD1, 113}, {0xBAD2, 114}, {0xBAD9, 115},
    {0xBADB, 116}, {0xBADF, 117}, {0xBAE4, 118}, {0xBAED, 119},
    {0xBAF4, 120}, {0xBBA8, 121}, {0xBBB1, 122}, {0xBBB6, 123},
    {0xBBB9, 110}, {0xBBBA, 123}, {0xBBC4, 124}, {0xBBD2, 125},
    {0xBBE7, 126}, {0xBBED, 127}, {0xBBF7, 128}, {0xBCCE, 129},
    {0xBCDF, 130}, {0xBCF7, 131}, {0xBCF8, 130}, {0xBDA9, 132},
    {0xBDB6, 133}, {0xBDC0, 134}, {0xBDC1, 133}, {0xBDD2, 135},
    {0xBDDB, 136}, {0xBDDC, 135}, {0xBDE5, 128}, {0xBDE6, 135},
    {0xBDED, 137}, {0xBEA3, 138}, {0xBEBC, 139}, {0xBEBE, 140},
    {0xBECF, 136}, {0xBEE8, 141}, {0xBEEF, 134}, {0xBEF9, 142},
    {0xBFA6, 143}, {0xBFA9, 95}, {0xBFAA, 144}, {0xBFAF, 131},
    {0xBFB5, 145}, {0xBFBC, 146}, {0xBFC0, 147}, {0xBFCF, 148},
    {0xBFD3, 149}, {0xBFD5, 150}, {0xBFD9, 151}, {0xBFDD, 152},
    {0xBFE4, 153}, {0xBFE9, 154}, {0xBFED, 155}, {0xBFEF, 156},
    {0xBFF7, 157}, {0xBFFE, 107}, {0xC0A1, 157}, {0xC0A4, 158},
    {0xC0A8, 159}, {0xC0AC, 160}, {0xC0B3, 161}, {0xC0B6, 162},
    {0xC0C5, 163}, {0xC0CC, 164}, {0xC0D5, 165}, {0xC0D6, 166},
    {0xC0D7, 165}, {0xC0DF, 166}, {0xC0E0, 165}, {0xC0E2, 167},
    {0xC0E5, 168}, {0xC1A9, 169}, {0xC1AA, 170}, {0xC1B8, 171},
    {0xC1C3, 172}, {0xC1CA, 164}, {0xC1CB, 166}, {0xC1CC, 172},
    {0xC1D0, 173}, {0xC1D5, 174}, {0xC1E1, 175}, {0xC1EF, 176},
    {0xC1FA, 177}, {0xC2A5, 178}, {0xC2AB, 179}, {0xC2BF, 180},
    {0xC2CD, 181}, {0xC2D3, 182}, {0xC2D5, 183}, {0xC2DC, 184},
    {0xC2E8, 185}, {0xC2F1, 186}, {0xC2F7, 187}, {0xC3A2, 188},
    {0xC3A8, 189}, {0xC3B4, 190}, {0xC3B5, 191}, {0xC3C5, 192},
    {0xC3C8, 193}, {0xC3D0, 194}, {0xC3DE, 195}, {0xC3E7, 196},
    {0xC3EF, 197}, {0xC3F1, 198}, {0xC3F7, 199}, {0xC3FD, 200},
    {0xC3FE, 201}, {0xC4B1, 202}, {0xC4B4, 203}, {0xC4C3, 204},
    {0xC4CA, 205}, {0xC4CF, 206}, {0xC4D2, 207}, {0xC4D3, 208},
    {0xC4D8, 209}, {0xC4D9, 210}, {0xC4DB, 211}, {0xC4DC, 212},
    {0xC4DD, 213}, {0xC4E8, 214}, {0xC4EF, 215}, {0xC4F1, 216},
    {0xC4F3, 217}, {0xC4FA, 218}, {0xC4FB, 219}, {0xC5A3, 220},
    {0xC5A7, 221}, {0xC5AB, 222}, {0xC5AE, 223}, {0xC5AF, 224},
    {0xC5B0, 225}, {0xC5B2, 226}, {0xC5B6, 227}, {0xC5B7, 228},
    {0xC5BE, 229}, {0xC5C4, 230}, {0xC5CA, 231}, {0xC5D2, 232},
    {0xC5D7, 233}, {0xC5DE, 234}, {0xC5E7, 235}, {0xC5E9, 236},
    {0xC5F7, 15}, {0xC6AA, 237}, {0xC6AE, 238}, {0xC6B2, 239},
    {0xC6B4, 240}, {0xC6B9, 241}, {0xC6C2, 21}, {0xC6CA, 242},
    {0xC6CB, 89}, {0xC6DA, 243}, {0xC6FE, 244}, {0xC7A3, 245},
    {0xC7B9, 246}, {0xC7C1, 247}, {0xC7D0, 248}, {0xC7D1, 129},
    {0xC7D2, 248}, {0xC7D5, 249}, {0xC7E0, 250}, {0xC7ED, 251},
    {0xC7EF, 252}, {0xC7F7, 253}, {0xC8A6, 254}, {0xC8B1, 255},
    {0xC8B9, 256}, {0xC8BB, 257}, {0xC8BF, 258}, {0xC8C4, 259},
    {0xC8C7, 260}, {0xC8C9, 261}, {0xC8D3, 262}, {0xC8D5, 263},
    {0xC8D6, 264}, {0xC8E0, 265}, {0xC8E3, 266}, {0xC8ED, 267},
    {0xC8EF, 268}, {0xC8F2, 269}, {0xC8F4, 270}, {0xC8F6, 271},
    {0xC8F9, 272}, {0xC8FD, 273}, {0xC9A3, 274}, {0xC9A6, 275},
    {0xC9AA, 276}, {0xC9AD, 277}, {0xC9AE, 278}, {0xC9AF, 279},
    {0xC9B8, 280}, {0xC9BA, 281}, {0xC9CA, 282}, {0xC9D2, 283},
    {0xC9DD, 284}, {0xC9E9, 285}, {0xC9F9, 286}, {0xCAA6, 40},
    {0xCAB2, 285}, {0xCAB3, 40}, {0xCAD5, 287}, {0xCADF, 288},
    {0xCBA2, 289}, {0xCBA4, 290}, {0xCBA8, 291}, {0xCBAA, 292},
    {0xCBAD, 293}, {0xCBB1, 294}, {0xCBB5, 295}, {0xCBB9, 296},
    {0xCBC5, 50}, {0xCBC6, 40}, {0xCBC7, 296}, {0xCBC9, 297},
    {0xCBD1, 298}, {0xCBD5, 299}, {0xCBE1, 300}, {0xCBE4, 301},
    {0xCBEF, 302}, {0xCBF2, 303}, {0xCBFA, 304}, {0xCCA5, 305},
    {0xCCAE, 306}, {0xCCC0, 307}, {0xCCCD, 308}, {0xCCD8, 309},
    {0xCCD9, 310}, {0xCCDD, 311}, {0xCCEC, 312}, {0xCCF4, 313},
    {0xCCF9, 314}, {0xCCFC, 315}, {0xCDA8, 316}, {0xCDB5, 317},
    {0xCDB9, 318}, {0xCDC4, 319}, {0xCDC6, 320}, {0xCDCC, 321},
    {0xCDCF, 322}, {0xCDDA, 323}, {0xCDE1, 324}, {0xCDE3, 325},
    {0xCDF4, 326}, {0xCDFE, 327}, {0xCEC1, 328}, {0xCECB, 329},
    {0xCECE, 330}, {0xCED7, 331}, {0xCEF4, 332}, {0xCFB9, 333},
    {0xCFC3, 279}, {0xCFC4, 333}, {0xCFC6, 334}, {0xCFE0, 335},
    {0xCFF4, 336}, {0xCFF7, 337}, {0xCFF8, 336}, {0xD0A8, 338},
    {0xD0BD, 339}, {0xD0C7, 340}, {0xD0D6, 341}, {0xD0DD, 342},
    {0xD0E6, 343}, {0xD0F3, 43}, {0xD0F4, 343}, {0xD0F9, 344},
    {0xD1A5, 337}, {0xD1AB, 345}, {0xD1B9, 346}, {0xD1C9, 347},
    {0xD1EA, 348}, {0xD1FB, 349}, {0xD2AC, 350}, {0xD2BB, 351},
    {0xD2F0, 352}, {0xD3A2, 353}, {0xD3B4, 354}, {0xD3B5, 355},
    {0xD3C4, 356}, {0xD3D8, 357}, {0xD3F5, 343}, {0xD3F6, 357},
    {0xD4A7, 358}, {0xD4BB, 359}, {0xD4BF, 349}, {0xD4C0, 359},
    {0xD4C5, 360}, {0xD4D1, 361}, {0xD4D4, 362}, {0xD4DB, 363},
    {0xD4DF, 364}, {0xD4E2, 365}, {0xD4F0, 366}, {0xD4F4, 367},
    {0xD4F5, 368}, {0xD4F6, 369}, {0xD4F8, 29}, {0xD4F9, 369},
    {0xD4FA, 370}, {0xD4FE, 346}, {0xD5A1, 370}, {0xD5A6, 361},
    {0xD5A7, 370}, {0xD5AA, 371}, {0xD5B0, 372}, {0xD5B7, 214},
    {0xD5B8, 372}, {0xD5C1, 34}, {0xD5D0, 373}, {0xD5DA, 374},
    {0xD5E4, 375}, {0xD5F4, 376}, {0xD6A1, 375}, {0xD6A2, 376},
    {0xD6A5, 377}, {0xD6D0, 378}, {0xD6DB, 379}, {0xD6E9, 380},
    {0xD7A5, 381}, {0xD7A6, 373}, {0xD7A7, 382}, {0xD7A8, 383},
    {0xD7AE, 384}, {0xD7B5, 47}, {0xD7B6, 385}, {0xD7BB, 386},
    {0xD7BD, 387}, {0xD7C1, 388}, {0xD7C2, 387}, {0xD7C5, 374},
    {0xD7C6, 387}, {0xD7C8, 389}, {0xD7D0, 362}, {0xD7D1, 389},
    {0xD7D7, 390}, {0xD7DE, 391}, {0xD7E2, 392}, {0xD7EA, 393},
    {0xD7EC, 394}, {0xD7F0, 395}, {0xD7F2, 388}, {0xD7F5, 370},
    {0xD7F6, 388},
};

const char *pinyin_lookup_gb(uint8_t hi, uint8_t lo)
{
    uint16_t code = ((uint16_t)hi << 8) | lo;
    size_t left = 0;
    size_t right = sizeof(s_runs) / sizeof(s_runs[0]);
    size_t best = right;

    if (code < s_runs[0].code || code > 0xD7F9)
        return NULL;

    // 找最后一个起始码位 <= code 的段
    while (left < right) {
        size_t mid = (left + right) / 2;

        if (s_runs[mid].code <= code) {
            best = mid;
            left = mid + 1;
        } else {
            right = mid;
        }
    }
    if (best == sizeof(s_runs) / sizeof(s_runs[0]))
        return NULL;
    return s_syllables[s_runs[best].syl];
}
