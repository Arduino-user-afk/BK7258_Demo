/*
 * Edge Impulse 模型调用封装。
 * 本文件只包含模型 SDK 头文件，不包含 Armino 头文件，
 * 避免 TFLite 的 int32/uint32 别名与 Armino 的 bk_typedef.h 冲突。
 */
#include "asr_model.h"

#include "edge-impulse-sdk/classifier/ei_run_classifier.h"

static const int16_t *s_pcm;   // 当前待推理的 PCM 缓冲，由 asr_model_run() 设置

/*
 * 给模型提供原始音频数据：把 int16 PCM 转成 float。
 * offset/length：样本偏移和数量；out_ptr：输出浮点缓冲。
 * 返回 EIDSP_OK 成功，EIDSP_PARAMETER_INVALID 越界。
 */
static int asr_get_signal_data(size_t offset, size_t length, float *out_ptr)
{
    if (offset + length > EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE)
        return EIDSP_PARAMETER_INVALID;

    for (size_t i = 0; i < length; i++)
        out_ptr[i] = (float)s_pcm[offset + i];

    return EIDSP_OK;
}

void asr_model_init(void)
{
    run_classifier_init();
}

uint32_t asr_model_run(const int16_t *pcm, const char **labels, float *scores, uint32_t max)
{
    signal_t signal;
    ei_impulse_result_t result;
    EI_IMPULSE_ERROR ret;
    uint32_t count;

    if (!pcm || !labels || !scores || max == 0)
        return 0;

    s_pcm = pcm;
    signal.total_length = EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE;
    signal.get_data = &asr_get_signal_data;

    ret = run_classifier(&signal, &result, false);
    if (ret != EI_IMPULSE_OK) {
        ei_printf("run_classifier failed, ret=%d\n", (int)ret);
        return 0;
    }

    count = EI_CLASSIFIER_LABEL_COUNT;
    if (count > max)
        count = max;

    for (uint32_t i = 0; i < count; i++) {
        labels[i] = result.classification[i].label;
        scores[i] = result.classification[i].value;
    }

    return count;
}
