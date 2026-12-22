#ifndef __ASR_MODEL_H__
#define __ASR_MODEL_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 初始化 Edge Impulse 模型状态。
 * 在首次调用 asr_model_run() 前调用一次。
 */
void asr_model_init(void);

/*
 * 对 1 秒 16kHz 单声道 PCM 执行一次分类推理。
 * pcm：输入 PCM，长度必须为 16000 个样本。
 * labels：输出各类别名数组，字符串由模型静态持有，无需释放。
 * scores：输出各类别置信度数组，范围 0~1。
 * max：labels/scores 数组容量。
 * 返回实际输出的类别数（5），0 表示推理失败。
 */
uint32_t asr_model_run(const int16_t *pcm, const char **labels, float *scores, uint32_t max);

#ifdef __cplusplus
}
#endif

#endif /* __ASR_MODEL_H__ */
