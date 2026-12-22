/*
 * MAX98357 + SD 卡 + 三按键音乐播放器入口
 *
 * 硬件连接：
 *   TF 卡（SPI 模式）：P2=CLK，P3=CS，P4=MOSI，P5=MISO，P15=CD
 *   MAX98357：P6=BCLK，P7=LRC，P9=DIN，VIN=3V3，GND=GND
 *   按键：P17=上一首，P16=下一首，P14=暂停/继续（内部上拉，低电平按下）
 *
 * 运行流程：
 *   1. 初始化按键 GPIO（P14/P16/P17）
 *   2. 挂载 TF 卡到 /sd0，未插卡时每 2 秒重试
 *   3. 初始化音频播放器（file source + 多格式 decoder + MAX98357 sink）
 *   4. 扫描 /sd0 根目录音频文件并打印列表，默认选中第一首但不自动播放
 *   5. 主循环每 10ms 扫描按键：P14 开始/暂停/继续，P17/P16 切换曲目，默认音量 10%
 */

#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <components/log.h>

#include "audio_osi_wrapper.h"
#include "sd_card_spi.h"
#include "key_scan.h"
#include "audio_decoder.h"

#define TAG "MUSIC_APP"

int main(void)
{
    bk_err_t ret;

    bk_init();

    // 只初始化音频 OSI 适配层（Helix MP3/AAC 等解码库依赖它获取内存分配函数）。
    // 官方例程的 media_service_init() 会连带初始化视频通路，本工程只需要音频，
    // 直接调用 bk_audio_osi_funcs_init() 可节省约 16KB Flash。
    ret = bk_audio_osi_funcs_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "audio osi funcs init failed, ret=%d\n", ret);
        return 0;
    }

    BK_LOGI(TAG, "MAX98357 SD music player start\n");
    BK_LOGI(TAG, "SD: P2=CLK P3=CS P4=MOSI P5=MISO P15=CD\n");
    BK_LOGI(TAG, "MAX98357: P6=BCLK P7=LRC P9=DIN\n");
    BK_LOGI(TAG, "keys: P17=prev P16=next P14=pause/resume\n");

    // 先配置按键，保证后续挂载或播放大延时期间按键引脚状态确定
    ret = key_scan_init();
    if (ret != BK_OK) {
        // 按键 GPIO 初始化失败属于底层外设异常，无法继续响应控制，直接结束
        BK_LOGE(TAG, "key scan init failed, ret=%d\n", ret);
        return 0;
    }

    // 没插卡、卡未格式化或 SPI 异常时会一直重试，插卡后自动继续，无需复位
    while (sd_mount() != 0) {
        BK_LOGW(TAG, "SD mount failed, check card/wiring, retry in 2s\n");
        rtos_delay_milliseconds(2000);   // 挂载重试间隔 2s
    }
    BK_LOGI(TAG, "SD card mounted at /sd0\n");

    if (audio_player_init() != BK_OK) {
        // 播放器创建失败无法恢复，停在这里等待复位排查
        BK_LOGE(TAG, "audio player init failed\n");
        while (1)
            rtos_delay_milliseconds(1000);   // 错误现场保持 1s 循环，避免空转
    }

    if (audio_player_scan() != BK_OK) {
        // 卡里没有支持的音频文件时仍进入主循环，方便后续按复位重新扫描
        BK_LOGW(TAG, "no audio file found, put .mp3/.wav/... files in /sd0 and reset\n");
    }

    while (1) {
        // 每轮扫描一次按键；key_scan() 内部已消抖，一次按下只返回一次事件
        uint8_t events = key_scan();

        if (events & KEY_EVENT_PREV)
            audio_player_prev();
        if (events & KEY_EVENT_NEXT)
            audio_player_next();
        if (events & KEY_EVENT_PLAY)
            audio_player_toggle_pause();

        rtos_delay_milliseconds(10);   // 按键扫描周期 10ms
    }

    return 0;
}
