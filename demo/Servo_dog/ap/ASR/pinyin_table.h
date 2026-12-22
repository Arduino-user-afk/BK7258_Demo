// GB2312 一级汉字拼音表：按 GB2312 码位分段，供语音文本模糊匹配使用
#ifndef PINYIN_TABLE_H
#define PINYIN_TABLE_H

#include <stdint.h>

/* 根据 GB2312 双字节汉字返回不带声调的拼音音节，非一级汉字返回 NULL */
const char *pinyin_lookup_gb(uint8_t hi, uint8_t lo);

#endif
