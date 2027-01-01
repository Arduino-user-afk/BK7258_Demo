#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
把静态表情图片和 GIF 动画转换成 BK7258 固件可直接使用的 C 数组。

生成文件：ap/image_data.h、ap/image_data.c
- 静态图片：缩放为 240x240，RGB565，每像素 2 字节；
- GIF 动画：每帧合成到白色背景后缩放为 120x160，16 色调色板，4bpp
  （每字节两个像素），再做 RLE 压缩（每段 [count][value]，count 最大 255）；
  软件 SPI 每像素约 23us，120x160 一帧约 442ms，79 帧约 35s。
"""

import os
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STATIC_PATH = os.path.join(ROOT, "GIF动画", "表情包1.jpg")
GIF_PATH = os.path.join(ROOT, "GIF动画", "奶龙大笑.gif")

IMG_W, IMG_H = 240, 240
GIF_W, GIF_H = 120, 160
GIF_COLORS = 16


def rgb565(r, g, b):
    """RGB888 -> RGB565 原生 16 位值，发送时由驱动按高字节在前输出"""
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def gen_static():
    im = Image.open(STATIC_PATH).convert("RGB").resize((IMG_W, IMG_H), Image.LANCZOS)
    return [rgb565(r, g, b) for (r, g, b) in im.getdata()]


def rle_encode(data):
    """RLE 编码：连续相同字节合并为 [count][value]，count 范围 1..255"""
    out = bytearray()
    prev = data[0]
    cnt = 1
    for b in data[1:]:
        if b == prev and cnt < 255:
            cnt += 1
        else:
            out.append(cnt)
            out.append(prev)
            prev = b
            cnt = 1
    out.append(cnt)
    out.append(prev)
    return bytes(out)


def gen_gif():
    gif = Image.open(GIF_PATH)
    frames = []
    for i in range(gif.n_frames):
        gif.seek(i)
        rgba = gif.convert("RGBA")
        # GIF 透明区域原来是绿幕色，这里合成到白色背景，与 wait 界面背景一致
        bg = Image.new("RGBA", rgba.size, (255, 255, 255, 255))
        bg.alpha_composite(rgba)
        frames.append(bg.convert("RGB").resize((GIF_W, GIF_H), Image.LANCZOS))

    # 用全部帧拼成一张长图统一取 16 色调色板，避免逐帧配色闪烁
    canvas = Image.new("RGB", (GIF_W * len(frames), GIF_H))
    for i, im in enumerate(frames):
        canvas.paste(im, (i * GIF_W, 0))
    pal_img = canvas.quantize(colors=GIF_COLORS, method=Image.MEDIANCUT)
    pal = pal_img.getpalette()[:GIF_COLORS * 3]
    pal565 = [rgb565(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2]) for i in range(GIF_COLORS)]

    offsets = [0]
    blob = bytearray()
    for im in frames:
        idx = list(im.quantize(palette=pal_img, dither=Image.NONE).getdata())
        # 4bpp：高 4 位是左边像素，低 4 位是右边像素
        buf = bytearray()
        for i in range(0, len(idx), 2):
            buf.append(((idx[i] & 0xF) << 4) | (idx[i + 1] & 0xF))
        blob += rle_encode(buf)
        offsets.append(len(blob))
    return pal565, offsets, bytes(blob)


def write_array_u8(f, data, per_line=16):
    for i in range(0, len(data), per_line):
        chunk = data[i:i + per_line]
        f.write("    " + ",".join("0x%02X" % b for b in chunk) + ",\n")


def write_array_u16(f, data, per_line=12):
    for i in range(0, len(data), per_line):
        chunk = data[i:i + per_line]
        f.write("    " + ",".join("0x%04X" % v for v in chunk) + ",\n")


def main():
    static = gen_static()
    pal, offsets, blob = gen_gif()

    h_path = os.path.join(ROOT, "ap", "image_data.h")
    with open(h_path, "w", encoding="utf-8") as f:
        f.write("""/*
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

#define IMG_W            %d
#define IMG_H            %d
#define GIF_W            %d
#define GIF_H            %d
#define GIF_FRAMES       %d
#define GIF_COLORS       %d

extern const uint16_t static_img[IMG_W * IMG_H];
extern const uint16_t gif_palette[GIF_COLORS];
extern const uint32_t gif_offsets[GIF_FRAMES + 1];
extern const uint8_t  gif_data[];
""" % (IMG_W, IMG_H, GIF_W, GIF_H, len(offsets) - 1, GIF_COLORS))

    c_path = os.path.join(ROOT, "ap", "image_data.c")
    with open(c_path, "w", encoding="utf-8") as f:
        f.write("/* 由 tools/gen_image_data.py 自动生成，请勿手改 */\n")
        f.write('#include "image_data.h"\n\n')
        f.write("/* 240x240 静态表情图片，RGB565 原生值 */\n")
        f.write("const uint16_t static_img[IMG_W * IMG_H] __attribute__((aligned(4))) = {\n")
        write_array_u16(f, static)
        f.write("};\n\n")
        f.write("/* GIF 16 色调色板，RGB565 */\n")
        f.write("const uint16_t gif_palette[GIF_COLORS] __attribute__((aligned(4))) = {\n")
        f.write("    " + ",".join("0x%04X" % v for v in pal) + ",\n")
        f.write("};\n\n")
        f.write("/* 每帧 RLE 数据在 gif_data 中的偏移 */\n")
        f.write("const uint32_t gif_offsets[GIF_FRAMES + 1] __attribute__((aligned(4))) = {\n")
        for i in range(0, len(offsets), 8):
            chunk = offsets[i:i + 8]
            f.write("    " + ",".join("0x%06X" % o for o in chunk) + ",\n")
        f.write("};\n\n")
        f.write("/* GIF 逐帧 4bpp + RLE 数据：%dx%d，共 %d 帧，%d 字节 */\n" %
                (GIF_W, GIF_H, len(offsets) - 1, len(blob)))
        f.write("const uint8_t gif_data[%d] __attribute__((aligned(4))) = {\n" % len(blob))
        write_array_u8(f, blob)
        f.write("};\n")

    print("static: %d bytes, gif: %d frames, rle blob %d bytes (raw 4bpp %d bytes)" %
          (len(static) * 2, len(offsets) - 1, len(blob),
           (len(offsets) - 1) * (GIF_W * GIF_H // 2)))


if __name__ == "__main__":
    main()
