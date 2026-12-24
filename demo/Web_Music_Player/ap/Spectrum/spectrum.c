/*
 * 音频频谱分析：
 *   1. 从 MP3 解码后的 PCM 中取 512 帧；
 *   2. 左右声道分别做去直流 + Hann 窗，打包进一个复数数组做 512 点 FFT；
 *   3. 65Hz~16kHz 按对数分成 32 段，取每段峰值功率转 dB；
 *   4. 映射到 -76~-12 dBFS -> 0~100，供 OLED 柱状频谱显示。
 */
#include "spectrum.h"

#include <math.h>
#include <string.h>
#include <os/os.h>
#include <components/log.h>

#define TAG "spectrum"
#define SAMPLE_COUNT 512
#define PI_F 3.14159265358979323846f

static float s_window[SAMPLE_COUNT];
static float s_cos[SAMPLE_COUNT / 2];
static float s_sin[SAMPLE_COUNT / 2];
static float s_real[SAMPLE_COUNT];
static float s_imag[SAMPLE_COUNT];

static int16_t s_pcm[SAMPLE_COUNT * 2];      // 待分析的交错立体声 PCM
static int16_t s_snap[SAMPLE_COUNT * 2];     // 已满、等待 UI 分析的快照
static uint32_t s_frames;                    // s_pcm 中已收集帧数
static uint32_t s_rate;                      // 当前采样率
static uint32_t s_snap_rate;
static uint8_t s_ready;                      // s_snap 是否有新数据
static uint8_t s_bars[SPECTRUM_BARS];        // 当前柱高 0~100
static uint32_t s_last_data;                 // 最近一次收到有效频谱的时间 ms
static beken_mutex_t s_lock;

void spectrum_init(void)
{
    for (uint32_t i = 0; i < SAMPLE_COUNT; i++)
        s_window[i] = 0.5f * (1.0f - cosf(2.0f * PI_F * (float)i / (float)(SAMPLE_COUNT - 1)));
    for (uint32_t i = 0; i < SAMPLE_COUNT / 2; i++) {
        float angle = 2.0f * PI_F * (float)i / (float)SAMPLE_COUNT;
        s_cos[i] = cosf(angle);
        s_sin[i] = sinf(angle);
    }
    rtos_init_mutex(&s_lock);
    spectrum_reset();
}

void spectrum_reset(void)
{
    if (!s_lock) {
        s_frames = 0;
        s_ready = 0;
        s_rate = 0;
        memset(s_bars, 0, sizeof(s_bars));
        return;
    }
    rtos_lock_mutex(&s_lock);
    s_frames = 0;
    s_ready = 0;
    s_rate = 0;
    s_last_data = 0;
    memset(s_bars, 0, sizeof(s_bars));
    rtos_unlock_mutex(&s_lock);
}

void spectrum_feed(const int16_t *pcm, uint32_t frames, uint8_t channels, uint32_t rate)
{
    if (!pcm || !frames || !rate || !s_lock)
        return;

    rtos_lock_mutex(&s_lock);
    if (s_rate != rate) {
        s_rate = rate;
        s_frames = 0;
        s_ready = 0;
    }
    if (s_ready) {
        rtos_unlock_mutex(&s_lock);
        return;
    }

    uint32_t left = SAMPLE_COUNT - s_frames;
    uint32_t copy = frames < left ? frames : left;

    if (channels == 1) {
        for (uint32_t i = 0; i < copy; i++) {
            int16_t v = pcm[i];
            s_pcm[(s_frames + i) * 2] = v;
            s_pcm[(s_frames + i) * 2 + 1] = v;
        }
    } else {
        memcpy(s_pcm + s_frames * 2, pcm, copy * 2 * sizeof(int16_t));
    }
    s_frames += copy;
    if (s_frames == SAMPLE_COUNT) {
        memcpy(s_snap, s_pcm, sizeof(s_snap));
        s_snap_rate = rate;
        s_ready = 1;
        s_frames = 0;   // 下一轮重新收集 512 帧，避免重复分析旧快照
    }
    rtos_unlock_mutex(&s_lock);
}

static void analyze_spectrum(const int16_t *pcm, uint32_t rate, uint8_t *levels)
{
    const float full_scale = 32768.0f;
    const float reference = full_scale * (SAMPLE_COUNT / 4.0f);
    float mean_l = 0;
    float mean_r = 0;

    for (uint32_t i = 0; i < SAMPLE_COUNT; i++) {
        mean_l += pcm[2 * i];
        mean_r += pcm[2 * i + 1];
    }
    mean_l /= SAMPLE_COUNT;
    mean_r /= SAMPLE_COUNT;

    // 左右声道打包进一个复数 FFT，输入按位反转顺序写入
    const uint32_t nyquist = SAMPLE_COUNT / 2;
    for (uint32_t i = 0, j = 0; i < SAMPLE_COUNT; i++) {
        s_real[j] = (pcm[2 * i] - mean_l) * s_window[i];
        s_imag[j] = (pcm[2 * i + 1] - mean_r) * s_window[i];
        uint32_t bit = nyquist;
        while (bit && (j & bit)) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
    }

    for (uint32_t span = 2; span <= SAMPLE_COUNT; span *= 2) {
        const uint32_t half = span / 2;
        const uint32_t stride = SAMPLE_COUNT / span;

        for (uint32_t base = 0; base < SAMPLE_COUNT; base += span) {
            for (uint32_t off = 0; off < half; off++) {
                const uint32_t a = base + off;
                const uint32_t b = a + half;
                const float c = s_cos[off * stride];
                const float s = s_sin[off * stride];
                const float r = c * s_real[b] + s * s_imag[b];
                const float im = c * s_imag[b] - s * s_real[b];

                s_real[b] = s_real[a] - r;
                s_imag[b] = s_imag[a] - im;
                s_real[a] += r;
                s_imag[a] += im;
            }
        }
    }

    // 频段边界只和采样率有关，缓存后避免每次更新都做 powf/lroundf
    static uint32_t band_rate;
    static uint16_t band_first[SPECTRUM_BARS];
    static uint16_t band_last[SPECTRUM_BARS];
    if (band_rate != rate) {
        const float band_ratio = powf(fminf(16000.0f, rate * 0.5f) / 65.0f,
                                      1.0f / SPECTRUM_BARS);
        const float bins_per_hz = (float)SAMPLE_COUNT / (float)rate;
        float lower_hz = 65.0f;

        for (uint32_t bin = 0; bin < SPECTRUM_BARS; bin++) {
            const float upper_hz = lower_hz * band_ratio;
            uint32_t first = (uint32_t)lroundf(lower_hz * bins_per_hz);
            uint32_t last = (uint32_t)lroundf(upper_hz * bins_per_hz);
            lower_hz = upper_hz;
            if (first < 1)
                first = 1;
            if (last > nyquist)
                last = nyquist;
            if (last < first)
                last = first;
            band_first[bin] = (uint16_t)first;
            band_last[bin] = (uint16_t)last;
        }
        band_rate = rate;
    }

    for (uint32_t bin = 0; bin < SPECTRUM_BARS; bin++) {
        uint32_t first = band_first[bin];
        uint32_t last = band_last[bin];

        float peak_power = 0;
        for (uint32_t k = first; k <= last; k++) {
            uint32_t mirror = SAMPLE_COUNT - k;
            float power = s_real[k] * s_real[k] + s_imag[k] * s_imag[k] +
                          s_real[mirror] * s_real[mirror] + s_imag[mirror] * s_imag[mirror];
            if (power > peak_power)
                peak_power = power;
        }

        float power = peak_power / (4.0f * reference * reference);
        float db = 10.0f * log10f(fmaxf(power, 1.0e-10f));
        float level = (db + 76.0f) * (100.0f / 64.0f);
        if (level < 0)
            level = 0;
        if (level > 100)
            level = 100;
        levels[bin] = (uint8_t)level;
    }
}

void spectrum_update(void)
{
    static int16_t pcm[SAMPLE_COUNT * 2];
    uint8_t levels[SPECTRUM_BARS];
    uint32_t rate = 0;
    uint32_t now = rtos_get_time();

    if (!s_lock)
        return;

    rtos_lock_mutex(&s_lock);
    if (s_ready) {
        memcpy(pcm, s_snap, sizeof(pcm));
        rate = s_snap_rate;
        s_ready = 0;
        s_last_data = now;
    } else if (s_last_data && (uint32_t)(now - s_last_data) >= 500) {
        memset(s_bars, 0, sizeof(s_bars));
        s_last_data = 0;
    }
    rtos_unlock_mutex(&s_lock);

    if (!rate)
        return;

    analyze_spectrum(pcm, rate, levels);
    rtos_lock_mutex(&s_lock);
    memcpy(s_bars, levels, sizeof(levels));
    rtos_unlock_mutex(&s_lock);

    // 每秒打印一次最大柱高，方便串口确认频谱分析是否在产生数据
    static uint32_t log_time;
    if ((uint32_t)(now - log_time) >= 1000) {
        uint8_t max_level = 0;
        for (uint32_t i = 0; i < SPECTRUM_BARS; i++) {
            if (levels[i] > max_level)
                max_level = levels[i];
        }
        BK_LOGI(TAG, "rate=%u max_level=%u\r\n", (unsigned int)rate, max_level);
        log_time = now;
    }
}

void spectrum_snapshot(uint8_t bars[SPECTRUM_BARS])
{
    if (!bars)
        return;
    if (!s_lock) {
        memset(bars, 0, SPECTRUM_BARS);
        return;
    }
    rtos_lock_mutex(&s_lock);
    memcpy(bars, s_bars, SPECTRUM_BARS);
    rtos_unlock_mutex(&s_lock);
}
