// 32 段音频频谱分析接口（参考 ESP32 工程的 512 点 FFT + 对数频段算法）
#ifndef __SPECTRUM_H__
#define __SPECTRUM_H__

#include <stdint.h>

#define SPECTRUM_BARS 32

/* 初始化 FFT 窗函数、旋转因子和互斥锁，需在使用前调用一次 */
void spectrum_init(void);

/*
 * 输入解码后的 PCM 数据。
 * pcm：16bit 交错 PCM，单声道或双声道；
 * frames：每声道采样帧数；
 * channels：声道数 1 或 2；
 * rate：采样率 Hz；
 * 副作用：只做拷贝，满 512 帧后等待 UI 任务分析。
 */
void spectrum_feed(const int16_t *pcm, uint32_t frames, uint8_t channels, uint32_t rate);

/*
 * 分析最新 512 帧 PCM 并更新 32 个频段柱高。
 * 副作用：约 512 点 FFT 计算；长时间没有新数据时自动清零。
 */
void spectrum_update(void);

/* 获取当前 32 个频段柱高，范围 0~100 */
void spectrum_snapshot(uint8_t bars[SPECTRUM_BARS]);

/* 停止/切换歌曲时清空频谱 */
void spectrum_reset(void);

#endif
