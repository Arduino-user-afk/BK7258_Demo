// 汉字拼音表：根据 Unicode 码点查不带声调的拼音，供语音文本同音匹配使用
#ifndef PINYIN_TABLE_H
#define PINYIN_TABLE_H

#include <stdint.h>

/* 根据 Unicode 码点查找拼音音节，找不到返回 NULL */
const char *pinyin_lookup_char(uint32_t code);

#endif
