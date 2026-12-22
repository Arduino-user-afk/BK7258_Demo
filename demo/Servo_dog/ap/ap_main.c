/*
 * Servo_dog 入口：初始化舵机、OLED 表情、串口命令、网页控制和语音控制。
 * 蓝牙暂不接入。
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
#include "voice_control.h"

#define TAG "servo_dog"

int main(void)
{
    bk_init();
    BK_LOGI(TAG, "Servo_dog start\r\n");

    servo_calib_init();
    uart_cli_init();

    // 初始化舵机、OLED，默认 Face_Mode=0 显示睡觉表情
    Servo_Init();
    Face_Config();

    // 启动 bk7258_web 热点和网页控制（动作、表情、set_angle、fix 校准、终端）
    web_control_init();

    // 启动语音控制：WiFi STA 连接 FunASR，麦克风识别词条后触发对应动作
    voice_control_init();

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
        Action_Process(Action_Mode);
    }

    return 0;
}
