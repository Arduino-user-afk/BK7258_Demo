//控制关系 P25-右前 P23-右后 P24-左前 P22-左后
#ifndef SERVO_DOG_CONFIG_H
#define SERVO_DOG_CONFIG_H

#include <stdint.h>

// 动作模式变量：串口/网页命令修改该值，主循环按它执行动作
// 动作模式特殊值：0xFF 空闲（set_angle 保持输出），0xFE 停止（关闭 PWM）
enum {
    ACTION_MODE_IDLE = 0xFF,
    ACTION_MODE_STOP = 0xFE,
};

extern volatile uint16_t Action_Mode;
extern volatile uint16_t Action_Seq;
extern volatile uint16_t SpeedDelay;
extern volatile uint16_t SwingDelay;

/* 跨核读写 Action_Mode/Action_Seq 前同步 D-Cache，避免主循环读不到新命令 */
void action_ctrl_sync(void);

void Servo_Init(void);
void Servo_Angle1(int Angle);//P24-左前
void Servo_Angle2(int Angle);//P25-右前
void Servo_Angle3(int Angle);//P22-左后
void Servo_Angle4(int Angle);//P23-右后
void Action_relaxed_getdowm(void);
void Action_upright(void);
void Action_getdowm(void);
void Action_waving(void);//招手
void Action_sit(void);//坐下
void Action_Swing(void);//摇摆
void Action_advance(void);//前进
void Action_back(void);//后退
void Action_Lrotation(void);//左转
void Action_Rrotation(void);//右转
void Action_Process(uint16_t mode);
#endif
