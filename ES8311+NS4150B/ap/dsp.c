/*
 * 自适应反馈抑制（AFC）与软限幅 DSP 算法
 *
 * 处理流程：
 *   1. 每 128 个样本（16kHz 下 8ms）把输入数据放入检测块；
 *   2. 用加 Hann 窗的 Goertzel 算法估计 20 个频点的窄带幅度；
 *   3. 若某个频点明显高于所有频点平均值，并且连续多次出现，判定为啸叫；
 *   4. 把二阶 IIR 陷波器中心自动移到该频点，形成自适应陷波；
 *   5. 最多同时保留 2 个陷波点，可处理多个不同频率的啸叫；
 *   6. 陷波后再做轻微软限幅，抑制已经接近满幅的残留尖峰。
 *
 * 设计原则：
 *   - 只有检测到持续且突出的窄带峰才启用陷波，正常语音/音乐尽量不改音色；
 *   - 陷波器 Q 值较高、频带窄，未啸叫时保持旁路；
 *   - 1 秒内没有检测到啸叫则自动关闭陷波，避免长期压住某个频段。
 */

#include "dsp.h"

#include <math.h>
#include <string.h>

/* 内部处理块大小：128 点 @16kHz = 8ms，兼顾检测速度与计算量 */
#define DSP_BLOCK_SAMPLES       128
/* 频率检测点数：250Hz ~ 约 6.5kHz 对数分布，覆盖常见高音尖锐啸叫频段 */
#define DSP_BAND_NUM            23
/* 最多同时使用的陷波器数量 */
#define DSP_NOTCH_NUM           2
/* 同一个频点连续检测多少块后才启用陷波：3 块约 24ms */
#define DSP_CONFIRM_BLOCKS      3
/* 没有检测到啸叫多久后释放陷波：125 块约 1s */
#define DSP_RELEASE_BLOCKS      125
/* 绝对幅度门限（约 -30dBFS），低于此值认为是底噪，不做检测 */
#define DSP_ABS_MAG_THRESHOLD   1000.0f
/* 峰值 / 平均幅度门限，越大越不容易对正常语音误触发 */
#define DSP_PEAK_RATIO_THRESHOLD 8.0f
/* 陷波器品质因数：Q=5，1kHz 时 -3dB 带宽约 200Hz，覆盖格点误差 */
#define DSP_NOTCH_Q             5.0f
/* 软限幅门限：超过约 28000 才开始压缩，避免影响正常音量 */
#define DSP_LIMIT_LEVEL         28000.0f
/* 检测到啸叫时每次检测块降低的环路增益倍数（约 0.85 倍 = -1.4dB） */
#define DSP_AGC_DUCK_STEP       0.85f
/* 自动增益最低衰减到约 -28dB，避免完全静音后无法恢复 */
#define DSP_AGC_MIN_GAIN        0.04f
/* 没有啸叫时每块缓慢恢复增益（约 +0.026dB/8ms，约 3dB/s） */
#define DSP_AGC_RECOVER_STEP    1.003f
/* 输入块峰值超过该值（接近满幅）时，不论频率是否在检测网格上都强制压低增益 */
#define DSP_AGC_HARD_PEAK       23000.0f

#ifndef M_PI
#define M_PI                    3.14159265358979323846f
#endif

/* 二阶 IIR 陷波器（Direct Form II Transposed 结构） */
typedef struct {
    float b0, b1, b2;       // 前馈系数
    float a1, a2;           // 反馈系数
    float z1, z2;           // 滤波器状态
    float freq;             // 当前陷波中心频率 Hz
    float cand_freq;        // 待确认的候选啸叫频率 Hz
    uint8_t active;         // 1=陷波器已启用
    uint8_t confirm;        // 候选频率连续确认块数
    uint16_t idle_blocks;   // 距上次检测到该频率的块数，用于释放
} dsp_notch_t;

static float s_band_freq[DSP_BAND_NUM];      // 20 个检测频点频率
static float s_band_coef[DSP_BAND_NUM];      // Goertzel 系数 2*cos(2*pi*f/fs)
static float s_window[DSP_BLOCK_SAMPLES];    // Hann 窗
static float s_window_sum;                   // 窗函数累加和，用于归一化
static int16_t s_block[DSP_BLOCK_SAMPLES];   // 检测块原始输入缓存
static uint32_t s_block_fill;                // 检测块已填充样本数
static dsp_notch_t s_notch[DSP_NOTCH_NUM];   // 自适应陷波器数组
static uint32_t s_sample_rate = 16000;       // 当前采样率
static float s_agc_gain = 1.0f;              // 防啸叫自动环路增益，1.0 表示不衰减

/*
 * 计算二阶陷波器系数（RBJ Audio EQ Cookbook 公式）。
 * notch：陷波器对象；freq：中心频率 Hz；sample_rate：采样率 Hz。
 * 副作用：更新 notch 的 b0/b1/b2/a1/a2，并清空历史状态。
 */
static void dsp_notch_set_coeff(dsp_notch_t *notch, float freq, uint32_t sample_rate)
{
    float w0 = (float)(2.0 * M_PI) * freq / (float)sample_rate;
    float sin_w0 = sinf(w0);
    float cos_w0 = cosf(w0);
    float alpha = sin_w0 / (2.0f * DSP_NOTCH_Q);
    float a0 = 1.0f + alpha;

    notch->b0 = 1.0f / a0;
    notch->b1 = (-2.0f * cos_w0) / a0;
    notch->b2 = 1.0f / a0;
    notch->a1 = (-2.0f * cos_w0) / a0;
    notch->a2 = (1.0f - alpha) / a0;
    notch->z1 = 0.0f;
    notch->z2 = 0.0f;
    notch->freq = freq;
}

/*
 * 清空一个陷波器的运行状态。
 * notch：陷波器对象。
 */
static void dsp_notch_clear(dsp_notch_t *notch)
{
    memset(notch, 0, sizeof(*notch));
}

/*
 * 初始化 DSP：生成检测频点、Goertzel 系数和 Hann 窗。
 * sample_rate：采样率，本工程为 16000Hz。
 * 副作用：重置所有陷波器状态。
 */
void dsp_init(uint32_t sample_rate)
{
    uint32_t i;
    /* 对数分布频点，300Hz 起步，每次乘 1.171 倍，覆盖到约 6kHz */
    float ratio = 1.171f;
    float freq = 300.0f;

    s_sample_rate = sample_rate ? sample_rate : 16000;
    s_window_sum = 0.0f;

    for (i = 0; i < DSP_BLOCK_SAMPLES; i++) {
        float w = (float)(2.0 * M_PI) * (float)i / (float)(DSP_BLOCK_SAMPLES - 1);
        s_window[i] = 0.5f - 0.5f * cosf(w);    // Hann 窗减少频率泄漏
        s_window_sum += s_window[i];
    }

    for (i = 0; i < DSP_BAND_NUM; i++) {
        s_band_freq[i] = freq;
        s_band_coef[i] = (float)(2.0 * cos((double)(2.0 * M_PI) * freq / (double)s_sample_rate));
        freq *= ratio;
    }

    dsp_reset();
}

/*
 * 清空检测块计数和所有陷波器状态。
 */
void dsp_reset(void)
{
    uint32_t i;

    s_block_fill = 0;
    memset(s_block, 0, sizeof(s_block));
    s_agc_gain = 1.0f;
    for (i = 0; i < DSP_NOTCH_NUM; i++)
        dsp_notch_clear(&s_notch[i]);
}

/*
 * 对一个 128 点检测块做谱分析，识别啸叫峰值并更新自适应陷波器。
 * 输入：s_block 中缓存的最新 128 个原始样本。
 * 副作用：可能启用/移动/释放陷波器。
 */
static void dsp_analyze_block(void)
{
    float mag[DSP_BAND_NUM];
    float avg = 0.0f;
    float max_mag = 0.0f;
    uint32_t max_idx = 0;
    uint32_t b, n;
    float norm = s_window_sum * 0.5f;   // 正弦幅度归一化系数
    float block_peak = 0.0f;
    uint32_t i;

    if (norm < 1.0f)
        norm = 1.0f;

    // 统计当前块原始峰值，作为高频啸叫/满幅自激的兜底判断
    for (n = 0; n < DSP_BLOCK_SAMPLES; n++) {
        float ax = fabsf((float)s_block[n]);
        if (ax > block_peak)
            block_peak = ax;
    }

    for (b = 0; b < DSP_BAND_NUM; b++) {
        float s1 = 0.0f;
        float s2 = 0.0f;
        float coef = s_band_coef[b];
        float power;

        for (n = 0; n < DSP_BLOCK_SAMPLES; n++) {
            float x = (float)s_block[n] * s_window[n];
            float s0 = x + coef * s1 - s2;
            s2 = s1;
            s1 = s0;
        }

        power = s1 * s1 + s2 * s2 - coef * s1 * s2;
        if (power < 0.0f)
            power = 0.0f;
        mag[b] = sqrtf(power) / norm;

        avg += mag[b];
        if (mag[b] > max_mag) {
            max_mag = mag[b];
            max_idx = b;
        }
    }
    avg /= (float)DSP_BAND_NUM;

    /* 先让所有已启用陷波器进入空闲计数，命中时再清零 */
    for (i = 0; i < DSP_NOTCH_NUM; i++) {
        if (s_notch[i].active && s_notch[i].idle_blocks < 0xFFFF)
            s_notch[i].idle_blocks++;
    }

    /* 幅度太小或不是窄带突出峰：不认为有啸叫 */
    if (max_mag < DSP_ABS_MAG_THRESHOLD ||
        max_mag < avg * DSP_PEAK_RATIO_THRESHOLD) {
        for (i = 0; i < DSP_NOTCH_NUM; i++) {
            dsp_notch_t *nt = &s_notch[i];
            if (nt->active && nt->idle_blocks >= DSP_RELEASE_BLOCKS)
                dsp_notch_clear(nt);
            nt->confirm = 0;                 // 候选峰不连续，重新计数
        }

        // 高频啸叫可能超出检测频段，若已经接近满幅同样强制压低增益
        if (block_peak >= DSP_AGC_HARD_PEAK) {
            s_agc_gain *= DSP_AGC_DUCK_STEP;
            if (s_agc_gain < DSP_AGC_MIN_GAIN)
                s_agc_gain = DSP_AGC_MIN_GAIN;
        } else if (s_agc_gain < 1.0f) {
            // 没有啸叫时缓慢恢复自动增益，避免音量长期偏小
            s_agc_gain *= DSP_AGC_RECOVER_STEP;
            if (s_agc_gain > 1.0f)
                s_agc_gain = 1.0f;
        }
        return;
    }

    /*
     * 检测到持续窄带峰：立即压低环路增益，确保即使陷波中心有偏差，
     * 总环路增益也能降到 1 以下，从根源上打断正反馈自激。
     */
    s_agc_gain *= DSP_AGC_DUCK_STEP;
    if (s_agc_gain < DSP_AGC_MIN_GAIN)
        s_agc_gain = DSP_AGC_MIN_GAIN;

    {
        float peak_freq = s_band_freq[max_idx];
        dsp_notch_t *hit = NULL;
        dsp_notch_t *free_notch = NULL;
        uint8_t matched = 0;

        /* 1. 已有启用陷波器靠近该频点：认为正在抑制这个啸叫 */
        for (i = 0; i < DSP_NOTCH_NUM; i++) {
            dsp_notch_t *nt = &s_notch[i];
            if (!nt->active)
                continue;
            if (fabsf(nt->freq - peak_freq) <= peak_freq * 0.18f) {
                hit = nt;
                nt->idle_blocks = 0;
                matched = 1;
                break;
            }
        }

        if (!matched) {
            /* 2. 尝试找一个空闲陷波器，并连续确认同一候选频率 */
            for (i = 0; i < DSP_NOTCH_NUM; i++) {
                dsp_notch_t *nt = &s_notch[i];
                if (nt->active)
                    continue;
                if (nt->confirm > 0 &&
                    fabsf(nt->cand_freq - peak_freq) <= peak_freq * 0.12f) {
                    nt->confirm++;
                } else {
                    nt->cand_freq = peak_freq;
                    nt->confirm = 1;
                }
                free_notch = nt;
                break;
            }

            if (free_notch && free_notch->confirm >= DSP_CONFIRM_BLOCKS) {
                dsp_notch_set_coeff(free_notch, free_notch->cand_freq, s_sample_rate);
                free_notch->active = 1;
                free_notch->idle_blocks = 0;
                free_notch->confirm = 0;
                hit = free_notch;
            }
        }

        if (hit) {
            /* 命中后保持确认清零，并释放长时间未命中的旧陷波器 */
            for (i = 0; i < DSP_NOTCH_NUM; i++) {
                dsp_notch_t *nt = &s_notch[i];
                if (nt->active && nt != hit && nt->idle_blocks >= DSP_RELEASE_BLOCKS)
                    dsp_notch_clear(nt);
            }
        }
    }
}

/*
 * 对单个样本做自适应陷波和软限幅。
 * x：输入样本（浮点）。
 * 返回：处理后的样本，已限制在 int16 范围内。
 */
static float dsp_filter_sample(float x)
{
    float y = x;
    uint32_t i;

    for (i = 0; i < DSP_NOTCH_NUM; i++) {
        dsp_notch_t *nt = &s_notch[i];
        float out;

        if (!nt->active)
            continue;

        out = nt->b0 * y + nt->z1;
        nt->z1 = nt->b1 * y - nt->a1 * out + nt->z2;
        nt->z2 = nt->b2 * y - nt->a2 * out;
        y = out;
    }

    // 防啸叫自动增益：检测到窄带啸叫时下降，无啸叫时缓慢恢复
    y *= s_agc_gain;

    /* 软限幅：超过门限后按 4:1 压缩，只处理接近满幅的尖峰 */
    if (y > DSP_LIMIT_LEVEL)
        y = DSP_LIMIT_LEVEL + (y - DSP_LIMIT_LEVEL) * 0.25f;
    else if (y < -DSP_LIMIT_LEVEL)
        y = -DSP_LIMIT_LEVEL + (y + DSP_LIMIT_LEVEL) * 0.25f;

    if (y > 32767.0f)
        y = 32767.0f;
    else if (y < -32768.0f)
        y = -32768.0f;

    return y;
}

/*
 * 处理一块 16bit 单声道 PCM（原地修改）。
 * pcm：PCM 缓冲；frames：样本数。
 * 副作用：滑动填满 128 点检测块并更新陷波器，随后逐样本滤波。
 */
void dsp_process(int16_t *pcm, uint32_t frames)
{
    uint32_t i;

    if (!pcm || frames == 0)
        return;

    for (i = 0; i < frames; i++) {
        float in = (float)pcm[i];

        // 用处理前的原始输入做检测，当缓存满 128 点时更新一次陷波参数
        s_block[s_block_fill++] = pcm[i];
        if (s_block_fill >= DSP_BLOCK_SAMPLES) {
            s_block_fill = 0;
            dsp_analyze_block();
        }

        pcm[i] = (int16_t)dsp_filter_sample(in);
    }
}
