// INMP441 + MAX98357 实时音频采集回放测试
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>

#include "Inmp441.h"
#include "max98357.h"

#define TAG "MIC_LOOP"

// 1：启动后先播放 400ms 1kHz 测试音，确认 MAX98357 输出通路正常；
// 调通后可将该宏改为 0 去掉上电提示音
#define STARTUP_BEEP_ENABLE     1

static int16_t s_pcm[INMP441_CHUNK_SAMPLES];   // 主循环 PCM 中转缓冲

#if STARTUP_BEEP_ENABLE
/*
 * 播放 400ms 的 1kHz 方波测试音：
 * 16kHz 采样率下每 16 个样本为一个周期（8 个 +6000、8 个 -6000），
 * 用小块数据持续写入 TX 环形缓冲，验证 group0 I2S 到 MAX98357 是否出声。
 */
static void play_startup_beep(void)
{
    static int16_t tone[INMP441_CHUNK_SAMPLES];
    uint32_t chunks = 50;      // 50 * 128 / 16000 = 400ms
    uint32_t i;

    for (i = 0; i < INMP441_CHUNK_SAMPLES; i++)
        tone[i] = (i & 8) ? 6000 : -6000;

    while (chunks--) {
        max98357_write(tone, INMP441_CHUNK_SAMPLES);
    }
}
#endif

int main(void)
{
    bk_init();  // 初始化 SDK 基础驱动（OS/时钟/串口等）

    BK_LOGI(TAG, "INMP441 + MAX98357 real-time loopback test start!\n");

    // 先初始化采集侧：同时调用 bk_i2s_driver_init() 初始化公共 I2S 驱动
    if (inmp441_init() != BK_OK) {
        BK_LOGE(TAG, "inmp441 init failed\n");
        return 0;
    }

    // 再初始化输出侧 group0；采样率与 INMP441 共用同一个宏，保证两组一致
    if (max98357_init(INMP441_SAMPLE_RATE) != BK_OK) {
        BK_LOGE(TAG, "max98357 init failed\n");
        inmp441_deinit();                       // 回滚已成功初始化的 group1/公共驱动
        return 0;
    }

    // 启动 group1 RX：INMP441 开始收到时钟并输出数据
    if (inmp441_start() != BK_OK) {
        BK_LOGE(TAG, "inmp441 start failed\n");
        max98357_deinit();                      // 回滚 group0
        inmp441_deinit();                       // 回滚 group1
        return 0;
    }

    // 启动 group0 TX：预填静音后 MAX98357 开始输出
    if (max98357_start() != BK_OK) {
        BK_LOGE(TAG, "max98357 start failed\n");
        max98357_deinit();                      // 回滚 group0
        inmp441_deinit();                       // 回滚 group1
        return 0;
    }
    play_startup_beep();                        // 上电提示音，验证功放通路

    while (1) {
        // 轮询采集：最多等待 20ms 收集数据，返回值 n 为本次 16bit 单声道样本数
        int n = inmp441_read(s_pcm, 20);
        if (n > 0) {
            max98357_write(s_pcm, (uint32_t)n);// 有有效 PCM 数据时，立即打包成 16R16L 立体声写入 TX 环形缓冲
        } else {

          rtos_delay_milliseconds(1);// 当前没有足够数据时让出 CPU 1ms，避免空转
        }
    }

    return 0;
}
