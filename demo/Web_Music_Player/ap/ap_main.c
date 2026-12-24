/*
 * 本地 SD 卡 MP3 音乐播放器入口：
 *   1. 初始化频谱分析、音频播放任务（SD 卡 / Helix MP3 / ES8311）；
 *   2. 初始化 OLED 歌曲名与频谱界面；
 *   3. 启动 SoftAP 热点和网页控制服务。
 */
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>

#include "audio_player.h"
#include "music_ui.h"
#include "music_web.h"
#include "spectrum.h"

#define TAG "music_main"

int main(void)
{
    bk_init();
    BK_LOGI(TAG, "local music player start (%s %s)\r\n", __DATE__, __TIME__);

    spectrum_init();
    audio_player_init();
    music_ui_init();
    music_web_init();

    while (1) {
        rtos_delay_milliseconds(1000);
    }
    return 0;
}
