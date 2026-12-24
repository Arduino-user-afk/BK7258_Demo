// 中文字形查询接口：只使用 SD 卡 /sd0/fonts/chinese-16.bin（CJK1 格式）
#ifndef __FONT_CN_H__
#define __FONT_CN_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * 从 SD 字库 /sd0/fonts/chinese-16.bin 查询一个汉字的 16x16 点阵。
 * cp：Unicode 码点；out：输出 32 字节，16 行 * 2 字节，最高位为最左像素。
 * 返回 true 表示找到字形，false 表示字库未打开或没有该字符。
 * 副作用：首次调用会打开 SD 字库并保持文件描述符，读取时加 SD 总线锁。
 */
bool font_cn_get_glyph(uint32_t cp, uint8_t out[32]);

#endif
