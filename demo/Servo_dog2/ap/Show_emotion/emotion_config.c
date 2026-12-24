#include "emotion_config.h"
#include "oled.h"
#include "ntp_clock.h"
#include "audio_player.h"

#include <stdbool.h>
#include <components/log.h>
#include <os/os.h>

#define TAG "emotion"

volatile uint16_t Face_Mode = 6;   // 上电默认显示 NTP 时钟界面
static bool s_oled_ready = false;
static bool s_mutex_ready = false;
static beken_mutex_t s_oled_mutex;

bk_err_t emotion_oled_ready(void)
{
    bk_err_t ret;

    if (!s_mutex_ready) {
        if (rtos_init_mutex(&s_oled_mutex) == BK_OK)
            s_mutex_ready = true;
    }
    if (s_oled_ready)
        return BK_OK;

    ret = OLED_Init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "OLED init failed, ret=%d\r\n", ret);
        return ret;
    }
    s_oled_ready = true;
    return BK_OK;
}

void emotion_oled_lock(void)
{
    if (s_mutex_ready)
        rtos_lock_mutex(&s_oled_mutex);
}

void emotion_oled_unlock(void)
{
    if (s_mutex_ready)
        rtos_unlock_mutex(&s_oled_mutex);
}

// 按 Face_Mode 选择整屏表情或 NTP 时钟并刷新
void Face_Config(void)
{
    static const uint8_t *const faces[6] = {
        Face_sleep,      //0 睡觉
        Face_stare,      //1 瞪大眼
        Face_happy,      //2 快乐
        Face_mania,      //3 狂热
        Face_very_happy, //4 非常快乐
        Face_eyes,       //5 眼睛
    };

    // 音乐播放时频谱界面优先级高于表情和时钟，暂停/停止后再恢复表情
    if (audio_player_is_active())
        return;

    if (Face_Mode == 6) {
        ntp_clock_draw();
        return;
    }
    if (Face_Mode > 6)
        return;
    if (emotion_oled_ready() != BK_OK)
        return;

    // 离开时钟界面时先停掉时钟绘制，避免任务在切回表情后覆盖屏幕
    ntp_clock_stop();
    emotion_oled_lock();
    OLED_Clear();
    OLED_ShowImage(0, 0, 128, 64, faces[Face_Mode]);
    if (OLED_Update() != BK_OK) {
        // 刷新失败时下次命令重新初始化 OLED
        s_oled_ready = false;
        BK_LOGE(TAG, "OLED update failed\r\n");
    }
    emotion_oled_unlock();
}
