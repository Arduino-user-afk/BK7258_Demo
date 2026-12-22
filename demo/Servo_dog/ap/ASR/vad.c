/*
 * 语音端点检测（VAD）与整句流式上传。
 *
 * 解决固定 2 秒切片把一句话切断的问题：
 *   持续采集 20ms PCM，先校准环境噪声，再按相对门限检测人声；
 *   检测到有效人声才开始上传，并带上说话前 200ms 的预录；
 *   持续说话期间通过 HTTP chunked 边采边发，停顿 300ms 后结束整句；
 *   最长 4 秒自动截断，避免噪声误触发时长时间等待。
 */
#include "vad.h"

#include <stdbool.h>
#include <string.h>
#include <components/log.h>
#include "mic.h"
#include "asr_net.h"

#define TAG "VAD"

static const uint32_t chunk_samples = 320;      // 20ms @ 16kHz
static const uint32_t pre_chunks = 10;          // 200ms 预录，避免吃掉句首
static const uint32_t start_chunks = 2;         // 连续 40ms 超过门限才认为开始说话
static const uint32_t silence_chunks = 15;      // 连续 300ms 静音认为说完
static const uint32_t max_chunks = 200;         // 单句最长 4s
static const uint32_t cal_chunks = 10;          // 启动时先采集 200ms 估计环境噪声
static const uint32_t min_thr = 250;            // 门限下限，防止极安静时误触发

static int16_t s_pre[10][320];                  // 预录环形缓冲，10 * 20ms
static uint32_t s_noise;                        // 环境噪声平均绝对值估计
static bool s_calibrated;                       // 是否已完成启动噪声校准

/* 计算一块 PCM 的平均绝对值，作为简单能量指标 */
static uint32_t chunk_level(const int16_t *pcm)
{
    uint32_t sum = 0;
    uint32_t i;

    for (i = 0; i < chunk_samples; i++) {
        int32_t v = pcm[i];

        if (v < 0)
            v = -v;
        sum += (uint32_t)v;
    }
    return sum / chunk_samples;
}

/* 首次运行先采集 200ms 环境噪声，避免固定门限高于/低于实际底噪 */
static bk_err_t calibrate_noise(void)
{
    int16_t chunk[320];
    uint32_t sum = 0;
    uint32_t i;

    for (i = 0; i < cal_chunks; i++) {
        if (mic_read_chunk(chunk, chunk_samples) != BK_OK)
            return BK_FAIL;
        sum += chunk_level(chunk);
    }
    s_noise = sum / cal_chunks;
    if (s_noise < 50)
        s_noise = 50;
    s_calibrated = true;

    BK_LOGI(TAG, "noise=%u\r\n", (unsigned int)s_noise);
    return BK_OK;
}

bk_err_t vad_run_once(const char *server_ip, uint16_t port, uint32_t sample_rate,
                      char *text, size_t text_size)
{
    int16_t chunk[320];
    uint32_t pre_count = 0;
    uint32_t pre_idx = 0;
    uint32_t speech_cnt = 0;
    uint32_t silence_cnt = 0;
    uint32_t total = 0;
    bool streaming = false;

    if (!server_ip || !text || text_size == 0)
        return BK_FAIL;

    text[0] = '\0';
    mic_reset();

    if (!s_calibrated && calibrate_noise() != BK_OK)
        return BK_FAIL;

    while (1) {
        uint32_t level;
        uint32_t thr;
        uint32_t quiet_thr;

        if (mic_read_chunk(chunk, chunk_samples) != BK_OK) {
            if (streaming)
                asr_net_stream_abort();
            return BK_FAIL;
        }

        level = chunk_level(chunk);
        // 门限随环境噪声变化：正常底噪的 2 倍再加余量，并限制上下界
        thr = s_noise * 2 + 150;
        if (thr < min_thr)
            thr = min_thr;
        if (thr > 2000)
            thr = 2000;
        // 结束门限低于开始门限，留回差；取中间值，避免底噪略高时一直判不到静音
        quiet_thr = s_noise + (thr - s_noise) / 2;

        if (!streaming) {
            // 未开始说话时把音频放进预录环，触发后可补发句首
            memcpy(s_pre[pre_idx], chunk, sizeof(chunk));
            pre_idx = (pre_idx + 1) % pre_chunks;
            if (pre_count < pre_chunks)
                pre_count++;

            if (level > thr) {
                speech_cnt++;
                if (speech_cnt >= start_chunks) {
                    uint32_t start;

                    if (asr_net_stream_begin(server_ip, port, sample_rate) != BK_OK)
                        return BK_FAIL;

                    // 预录环满时 pre_idx 指向最旧一块，否则从 0 开始
                    start = (pre_count < pre_chunks) ? 0 : pre_idx;
                    for (uint32_t i = 0; i < pre_count; i++) {
                        uint32_t idx = (start + i) % pre_chunks;

                        if (asr_net_stream_write(s_pre[idx], chunk_samples) != BK_OK) {
                            asr_net_stream_abort();
                            return BK_FAIL;
                        }
                    }

                    total = pre_count;
                    streaming = true;
                    silence_cnt = 0;
                    pre_count = 0;
                    pre_idx = 0;
                    speech_cnt = 0;
                }
            } else {
                speech_cnt = 0;
                s_noise = (s_noise * 15 + level) / 16;   // 只在安静时缓慢更新底噪
            }
            continue;
        }

        // 已开始说话：边采集边发送，不缓存整段音频
        if (asr_net_stream_write(chunk, chunk_samples) != BK_OK) {
            asr_net_stream_abort();
            return BK_FAIL;
        }
        total++;

        if (level > quiet_thr)
            silence_cnt = 0;
        else
            silence_cnt++;

        if (silence_cnt >= silence_chunks || total >= max_chunks)
            return asr_net_stream_end(text, text_size);
    }
}
