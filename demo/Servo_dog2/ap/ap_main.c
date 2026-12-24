/*
 * Servo_dog 入口：初始化舵机、OLED 表情/时钟、串口命令和网页控制。
 * 网页内支持语音文字输入和 WiFi 配网，NTP 时钟通过 STA 联网同步。
 */
#include "bk_private/bk_init.h"

#include <components/system.h>
#include <components/log.h>
#include <os/os.h>

#include "ServoDog_config.h"
#include "calibration.h"
#include "emotion_config.h"
#include "uart_cli.h"
#include "Web_control.h"
#include "ntp_clock.h"
#include "audio_player.h"
#include "spectrum.h"
#include "music_ui.h"
#include "dog_ctrl.h"

#define TAG "servo_dog"

int main(void)
{
    bk_init();
    BK_LOGI(TAG, "Servo_dog start\r\n");

    dog_ctrl_init();
    servo_calib_init();
    // 确认四路 fix 已同步到当前核心，避免首次上电姿态用到旧缓存
    servo_calib_sync();
    uart_cli_init();
    spectrum_init();
    audio_player_init();
    Servo_Init();
    Face_Config();
    music_ui_init();

    // 启动 bk7258_web 热点配网和网页控制（动作、表情、语音文字输入、时钟、校准、终端）
    web_control_init();
    ntp_clock_init();

    // 动作命令由 Action_Seq 触发，允许重复选择同一动作；动作到位后自动关闭 PWM
    // 上电默认动作也走同一流程，到位后关闭 PWM，联网前后都不持续抖动
    uint16_t last_seq = 0xFFFF;
    while (1) {
        // 网页/语音任务在 CPU1 写 Action_Mode/Action_Seq，这里同步后再读
        action_ctrl_sync();
        uint16_t seq = Action_Seq;// 读取动作序列号

        if (seq == last_seq) {
            rtos_delay_milliseconds(20);
            continue;
        }
        last_seq = seq;
        uint16_t mode = Action_Mode;
        Action_Process(mode);
        dog_ctrl_action_complete(seq, mode);
    }

    return 0;
}
