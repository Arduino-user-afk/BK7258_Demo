#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
BK7258 TFT_LCD_Video 上位机发送脚本：
    ffmpeg 解码视频/屏幕 -> 缩放 -> RGB565 大端 -> 串口分包发送 -> MCU 刷屏

用法示例：
    # 1) 播放视频文件（循环播放，默认端口 /dev/ttyUSB0，波特率 921600）
    python3 tools/video_stream.py video.mp4 --port /dev/ttyUSB0 --baud 921600

    # 2) 电脑副屏：抓取桌面（Linux 用 x11grab，Windows 用 gdigrab）
    python3 tools/video_stream.py --screen --screen-size 1920x1080 --port /dev/ttyUSB0

    # 3) 不依赖 ffmpeg 的测试图（验证接线、串口和刷屏）
    python3 tools/video_stream.py --test --port /dev/ttyUSB0

    # 4) 缩小分辨率提高帧率（MCU 端软件 SPI 每像素约 23us）
    python3 tools/video_stream.py video.mp4 --width 120 --height 160

协议（与 ap_main.c 一致）：
    帧头 10 字节：AA 55 01 w_lo w_hi h_lo h_hi format frame_id chk
                  format=0 表示 RGB565 大端，chk 为 cmd..frame_id 的异或
    像素数据：w*h*2 字节，每 1024 字节一块，MCU 回 'A' 后发下一块
    MCU 应答：'R' 收到帧头；'A' 收到一块；'E' 错误/超时
"""

import argparse
import os
import subprocess
import sys
import time

try:
    import serial
except ImportError:
    print("缺少 pyserial，请先执行: pip install pyserial")
    sys.exit(1)

SYNC0 = 0xAA
SYNC1 = 0x55
CMD_FRAME = 0x01
FMT_RGB565 = 0x00

ACK_READY = ord('R')
ACK_CHUNK = ord('A')
NACK = ord('E')

CHUNK_SIZE = 1024
# 允许同时有 3 块数据在途（已发出未收到 ACK），掩盖 USB 串口每块 ACK 的往返延迟；
# MCU 端 UART 软件 FIFO 为 4096 字节，最多缓存 3 块 1024 字节不会溢出。
CHUNK_WINDOW = 3

# RGB888 -> RGB565 大端字节查表，避免逐像素位运算
HI_R = bytes((((i >> 3) << 3) & 0xFF) for i in range(256))
HI_G = bytes((i >> 5) & 0xFF for i in range(256))
LO_G = bytes(((i & 0x1C) << 3) & 0xFF for i in range(256))
LO_B = bytes((i >> 3) for i in range(256))


def rgb888_to_rgb565be(raw, npx):
    """把 RGB888 原始帧转成 RGB565 大端字节串（ST7789 要求高字节在前）"""
    out = bytearray(npx * 2)
    j = 0
    for i in range(0, npx * 3, 3):
        r = raw[i]
        g = raw[i + 1]
        b = raw[i + 2]
        out[j] = HI_R[r] | HI_G[g]
        out[j + 1] = LO_G[g] | LO_B[b]
        j += 2
    return out


def wait_ack(ser, want, timeout=3.0):
    """等待 MCU 返回指定应答字节，超时或收到 NACK 抛异常"""
    deadline = time.time() + timeout
    while time.time() < deadline:
        b = ser.read(1)
        if not b:
            continue
        v = b[0]
        if v == want:
            return
        if v == NACK:
            raise RuntimeError("MCU 返回 NACK（帧头/数据接收超时）")
        # 其它字节忽略，继续等
    raise TimeoutError("等待 MCU 应答超时")


def send_frame(ser, rgb565, w, h, fid):
    """
    按协议发送一帧：帧头 -> 等 R -> 滑动窗口分块发送。
    不再每块都同步等 ACK，而是最多提前发 CHUNK_WINDOW 块，
    每收到一个 ACK 就补发一块，避免 USB 串口应答延迟拖慢整体速度。
    """
    header = bytes([
        SYNC0, SYNC1, CMD_FRAME,
        w & 0xFF, (w >> 8) & 0xFF,
        h & 0xFF, (h >> 8) & 0xFF,
        FMT_RGB565, fid & 0xFF,
    ])
    chk = 0
    for x in header[2:]:
        chk ^= x
    ser.write(header + bytes([chk]))
    wait_ack(ser, ACK_READY)

    total = (len(rgb565) + CHUNK_SIZE - 1) // CHUNK_SIZE
    acked = 0
    for idx in range(total):
        while idx - acked >= CHUNK_WINDOW:
            wait_ack(ser, ACK_CHUNK)
            acked += 1
        off = idx * CHUNK_SIZE
        ser.write(rgb565[off:off + CHUNK_SIZE])
    while acked < total:
        wait_ack(ser, ACK_CHUNK)
        acked += 1


def build_ffmpeg_cmd(args):
    """根据输入源组装 ffmpeg 解码命令，输出 rgb24 原始帧到 stdout"""
    vf = ("scale=%d:%d:force_original_aspect_ratio=decrease,"
          "pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black") % (
              args.width, args.height, args.width, args.height)

    cmd = ["ffmpeg", "-loglevel", "error"]

    if args.screen:
        if sys.platform.startswith("win"):
            cmd += ["-f", "gdigrab", "-framerate", str(args.fps), "-i", "desktop"]
        elif sys.platform == "darwin":
            cmd += ["-f", "avfoundation", "-framerate", str(args.fps), "-i", args.display]
        else:
            cmd += ["-f", "x11grab", "-framerate", str(args.fps),
                    "-video_size", args.screen_size, "-i", args.display]
    else:
        if args.loop:
            cmd += ["-stream_loop", "-1"]
        cmd += ["-i", args.source]

    # 抓屏时 gdigrab/x11grab 已按 framerate 出帧，不再用 -r 重采样，避免背压时丢帧/卡帧
    if not args.screen:
        cmd += ["-r", str(args.fps)]
    cmd += ["-vf", vf, "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]
    return cmd


def test_frame(w, h, idx):
    """不依赖 ffmpeg 的测试图：滚动的 8 色竖条 + 横向移动的白色方块"""
    colors = [
        (255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0),
        (0, 255, 255), (255, 0, 255), (255, 128, 0), (255, 255, 255),
    ]
    bar_w = max(1, w // len(colors))
    shift = (idx * 4) % w
    box = max(8, w // 8)
    bx = (idx * 6) % max(1, (w - box))
    by = h // 2 - box // 2

    raw = bytearray(w * h * 3)
    for y in range(h):
        row = y * w * 3
        for x in range(w):
            if bx <= x < bx + box and by <= y < by + box:
                r = g = b = 255
            else:
                r, g, b = colors[((x + shift) // bar_w) % len(colors)]
            p = row + x * 3
            raw[p] = r
            raw[p + 1] = g
            raw[p + 2] = b
    return raw


def main():
    parser = argparse.ArgumentParser(description="BK7258 ST7789 串口视频流发送工具")
    parser.add_argument("source", nargs="?", help="视频文件路径（使用 --screen/--test 时可省略）")
    parser.add_argument("--port", required=True, help="串口设备，如 /dev/ttyUSB0 或 COM5")
    parser.add_argument("--baud", type=int, default=921600, help="波特率，默认 921600")
    parser.add_argument("--width", type=int, default=240, help="发送宽度，默认 240")
    parser.add_argument("--height", type=int, default=240, help="发送高度，默认 240")
    parser.add_argument("--fps", type=int, default=10, help="解码/抓屏帧率，默认 10")
    parser.add_argument("--loop", action="store_true", default=True, help="视频文件循环播放（默认开启）")
    parser.add_argument("--once", dest="loop", action="store_false", help="视频只播一遍")
    parser.add_argument("--screen", action="store_true", help="抓取电脑桌面作为副屏")
    parser.add_argument("--screen-size", default="1920x1080", help="抓屏区域，默认 1920x1080")
    parser.add_argument("--display", default=os.environ.get("DISPLAY", ":0.0"),
                        help="Linux 显示器编号，默认 :0.0")
    parser.add_argument("--test", action="store_true", help="发送测试图案，不需要 ffmpeg")
    args = parser.parse_args()

    if args.width % 2 != 0 or args.height % 2 != 0:
        print("宽高必须为偶数")
        return 1
    if not args.test and not args.screen and not args.source:
        parser.error("需要提供视频文件，或使用 --screen / --test")
    if args.test and (args.source or args.screen):
        parser.error("--test 不能和视频文件或 --screen 同时使用")

    proc = None
    if not args.test:
        cmd = build_ffmpeg_cmd(args)
        if args.screen:
            print("ffmpeg 命令: " + " ".join(cmd))
        try:
            proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        except FileNotFoundError:
            print("未找到 ffmpeg，请先安装 ffmpeg 并加入 PATH（或先用 --test 测试）")
            return 1

    try:
        ser = serial.Serial(args.port, args.baud, timeout=0.1)
    except Exception as e:
        print("打开串口 %s 失败: %s" % (args.port, e))
        if proc:
            proc.kill()
        return 1

    ser.reset_input_buffer()

    npx = args.width * args.height
    frame_bytes = npx * 3
    print("串口 %s @ %d，分辨率 %dx%d，帧大小 %d 字节" %
          (args.port, args.baud, args.width, args.height, npx * 2))
    print("提示：MCU 端软件 SPI 约 23us/像素，%dx%d 单帧约 %.2fs" %
          (args.width, args.height, npx * 23e-6))

    frames = 0
    t0 = time.time()
    last_raw = None
    dup = 0

    try:
        while True:
            if args.test:
                raw = test_frame(args.width, args.height, frames)
            else:
                raw = proc.stdout.read(frame_bytes)
                if len(raw) < frame_bytes:
                    err = proc.stderr.read().decode(errors="replace") if proc.stderr else ""
                    if err:
                        print("ffmpeg 输出错误:\n" + err)
                    if args.loop and not args.screen:
                        print("视频播放结束，重新开始")
                        proc.kill()
                        proc = subprocess.Popen(build_ffmpeg_cmd(args),
                                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                        continue
                    print("视频播放结束")
                    break

            # 抓屏时检测连续相同帧，便于区分“抓屏没更新”和“刷屏慢”
            if raw == last_raw:
                dup += 1
                if dup == 5:
                    print("警告：连续 5 帧画面完全相同，请检查桌面是否有变化或硬件加速覆盖层")
            else:
                dup = 0
            last_raw = raw

            rgb565 = rgb888_to_rgb565be(raw, npx)
            send_frame(ser, rgb565, args.width, args.height, frames)

            frames += 1
            if frames % 5 == 0:
                dt = time.time() - t0
                print("已发送 %d 帧，%.2f 帧/秒" % (frames, 5.0 / dt))
                t0 = time.time()
    except KeyboardInterrupt:
        print("\n已停止，共发送 %d 帧" % frames)
    except Exception as e:
        print("发送出错: %s" % e)
        return 1
    finally:
        ser.close()
        if proc:
            proc.kill()
            try:
                err = proc.stderr.read().decode(errors="replace") if proc.stderr else ""
            except Exception:
                err = ""
            if err:
                print("ffmpeg 输出:\n" + err)
    return 0


if __name__ == "__main__":
    sys.exit(main())
