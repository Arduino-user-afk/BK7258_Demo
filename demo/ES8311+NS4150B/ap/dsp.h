#ifndef __DSP_H__
#define __DSP_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 方式 1（MCU 转发）使用的防啸叫 DSP 处理模块：
 *   1. 自适应陷波器（AFC）：检测窄带啸叫频率，动态把陷波器移到啸叫点；
 *   2. 软限幅：只在接近满幅时轻微压缩，避免刺耳破音。
 *
 * 注意：方式 2 的 PCM 在 ES8311 内部 ADC->DAC 直通，不经过 MCU，
 * 因此本 DSP 只作用于方式 1 的 MCU 转发通路。
 */

/*
 * 初始化 DSP 参数，内部按 16kHz 采样率预计算频率点和窗函数。
 * sample_rate：采样率，本工程固定使用 16000Hz。
 * 副作用：清空滤波器和检测状态。
 */
void dsp_init(uint32_t sample_rate);

/*
 * 对一块 16bit 单声道 PCM 做自适应陷波和软限幅处理（原地修改）。
 * pcm：输入输出 PCM 缓冲；frames：样本数。
 * 副作用：更新内部检测状态和陷波器系数，可能有极短处理延迟。
 */
void dsp_process(int16_t *pcm, uint32_t frames);

/*
 * 清空检测状态和陷波器历史，切换模式或重新开始测试时调用。
 */
void dsp_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* __DSP_H__ */
