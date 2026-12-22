/*
 * 麦克风采集适配层：根据 mic_init() 传入的类型选择 ES8311 或 INMP441，
 * 向网络层提供统一的 mic_read_chunk() PCM 读取回调。
 */
#include "mic.h"

#include <stdbool.h>
#include <string.h>
#include <os/os.h>
#include "es8311.h"
#include "Inmp441.h"

#define MIC_ES8311      0
#define MIC_INMP441     1

static uint8_t s_type;                              // 当前使用的麦克风类型
static bool s_first;                                // 本次上传是否还没读第一块
static int16_t s_buf[INMP441_CHUNK_SAMPLES];        // INMP441/丢弃旧数据缓冲
static uint32_t s_len;                              // INMP441 缓冲有效样本数
static uint32_t s_pos;                              // INMP441 下次待复制下标

/* 丢弃连接建立期间积压的旧音频，避免录音前的声音混入本次上传 */
static void mic_drain(void)
{
    if (s_type == MIC_ES8311) {
        while (es8311_i2s_read_mono(s_buf, 64) > 0) {
            // 只丢弃
        }
    } else {
        while (inmp441_read(s_buf, 0) > 0) {
            // 只丢弃
        }
        s_len = 0;
        s_pos = 0;
    }
}

bk_err_t mic_init(uint8_t select)
{
    bk_err_t ret;

    s_type = select;
    s_first = true;
    s_len = 0;
    s_pos = 0;

    if (select == MIC_ES8311)
        return es8311_init();

    if (select == MIC_INMP441) {
        ret = inmp441_init();
        if (ret != BK_OK)
            return ret;
        ret = inmp441_start();
        if (ret != BK_OK)
            inmp441_deinit();
        return ret;
    }

    return BK_FAIL;
}

void mic_reset(void)
{
    s_first = true;
}

bk_err_t mic_read_chunk(int16_t *buf, uint32_t samples)
{
    uint32_t got = 0;

    if (s_first) {
        mic_drain();
        s_first = false;
    }

    if (s_type == MIC_ES8311) {
        while (got < samples) {
            uint32_t frames = es8311_i2s_read_mono(buf + got, samples - got);

            got += frames;
            es8311_i2s_write_silence(2048);   // 维持 I2S 主时钟
            if (got < samples)
                rtos_delay_milliseconds(1);
        }
    } else {
        while (got < samples) {
            if (s_pos < s_len) {
                uint32_t cnt = s_len - s_pos;

                if (cnt > samples - got)
                    cnt = samples - got;
                memcpy(buf + got, &s_buf[s_pos], cnt * sizeof(int16_t));
                s_pos += cnt;
                got += cnt;
                continue;
            }

            int n = inmp441_read(s_buf, 5);

            if (n > 0) {
                s_len = (uint32_t)n;
                s_pos = 0;
            } else {
                rtos_delay_milliseconds(1);
            }
        }
    }

    return BK_OK;
}
