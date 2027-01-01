/*
 * 图片与 GIF 帧数据（由 tools/gen_image_data.py 自动生成，请勿手改）
 *
 * static_img : 240x240 RGB565 静态表情图片
 * gif_palette: GIF 16 色调色板，RGB565
 * gif_offsets: 每一帧 RLE 数据在 gif_data 中的起止偏移，共 GIF_FRAMES+1 项
 * gif_data   : 逐帧 4bpp（每字节两像素，高 4 位在左）+ RLE 数据
 *              RLE 每段 2 字节：[count][value]，count 1..255
 */
#pragma once

#include <stdint.h>

#define IMG_W            240
#define IMG_H            240
#define GIF_W            120
#define GIF_H            160
#define GIF_FRAMES       79
#define GIF_COLORS       16

extern const uint16_t static_img[IMG_W * IMG_H];
extern const uint16_t gif_palette[GIF_COLORS];
extern const uint32_t gif_offsets[GIF_FRAMES + 1];
extern const uint8_t  gif_data[];
