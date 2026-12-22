#ifndef MIC_H
#define MIC_H

#include <stdint.h>
#include <common/bk_include.h>

/*
 * 麦克风采集适配层：
 *   0 = ES8311（软件 I2C P42/P43 + I2S0 P6/P7/P8/P9）
 *   1 = INMP441（I2S group1 P40/P41/P42）
 * 由 voice_control.h 的 VOICE_MIC_SELECT 宏选择，只初始化其中一种。
 */

bk_err_t mic_init(uint8_t select);

/* 每轮上传开始前调用，下一次读取时清空 RX 中积压的旧数据 */
void mic_reset(void);

/* 网络层 PCM 回调：读取 samples 个单声道 16bit 采样 */
bk_err_t mic_read_chunk(int16_t *buf, uint32_t samples);

#endif
