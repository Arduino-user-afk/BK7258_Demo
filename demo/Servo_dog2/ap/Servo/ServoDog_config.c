//放这些控制动作的函数
#include "Servo.h"
#include "ServoDog_config.h"
#include "calibration.h"
#include <stdbool.h>
#include "os/os.h"
#include "components/log.h" 
#include "components/system.h"
#include "armstar.h"

// 控制变量：串口/网页任务修改，主循环按 Action_Mode 执行动作
volatile uint16_t Action_Mode = 0;
volatile uint16_t Action_Seq = 0;// 动作序列号，用于判断是否重复执行同一动作
volatile uint16_t SpeedDelay = 200;
volatile uint16_t SwingDelay = 6;

/*
 * Action_Mode/Action_Seq 相邻，位于同一条 32 字节 D-Cache 行。
 * 网页/语音任务运行在 CPU1，主循环运行在 CPU0，两核缓存不自动同步：
 * 写入后清理并失效该行，读取前也失效当前核缓存，确保命令能及时被主循环看到。
 */
static void sync_cache_line(const volatile void *addr)
{
	if (SCB->CLIDR & SCB_CLIDR_DC_Msk) {
		uint32_t line = (uint32_t)addr & ~0x1FU;

		SCB_CleanInvalidateDCache_by_Addr((uint32_t *)line, 32);
	}
}

void action_ctrl_sync(void)
{
	sync_cache_line(&Action_Mode);
	sync_cache_line(&Action_Seq);
}

/* 阻塞延时，单位 ms */
static void Delay_ms(uint16_t ms)
{
	rtos_delay_milliseconds(ms);
}

/* 把角度限制在舵机有效范围 0~180 */
static int limit_angle(int angle)
{
	if (angle < 0)
		return 0;
	if (angle > 180)
		return 180;
	return angle;
}

	/*舵机位置
	    1        2
	
	

	
	    3        4
	*/
	
	//舵机充当腿，括号里的值为0时表示的是腿向前进的方向甩，90度是站立
static servo_t my_servo1;//P24-左前
static servo_t my_servo2;//P25-右前
static servo_t my_servo3;//P22-左后
static servo_t my_servo4;//P23-右后

void Servo_Init(void){//使用软件PWM驱动舵机，脉宽范围 500~2500us
    servo_init(&my_servo1);
    servo_init(&my_servo2);
    servo_init(&my_servo3);
    servo_init(&my_servo4);

    // 先写入上电默认姿态，再连接 PWM，避免首个 20ms 周期先输出 90 度。
    // 这样主循环第一次执行动作时不会产生一次额外的回中动作。
    servo_write(&my_servo1, limit_angle(20 + fix_1));
    servo_write(&my_servo2, limit_angle(160 + fix_2));
    servo_write(&my_servo3, limit_angle(160 + fix_3));
    servo_write(&my_servo4, limit_angle(20 + fix_4));

    servo_attach(&my_servo1, GPIO_24);
    servo_attach(&my_servo2, GPIO_25);
    servo_attach(&my_servo3, GPIO_22);
    servo_attach(&my_servo4, GPIO_23);
}

// 四个角度接口只做范围限制；动作函数调用时显式加上 fix_1~fix_4
void Servo_Angle1(int Angle){//P25-右前
    servo_write(&my_servo1, limit_angle(Angle));
}
void Servo_Angle2(int Angle){//P23-右后
    servo_write(&my_servo2, limit_angle(Angle));
}
void Servo_Angle3(int Angle){//P24-左前
    servo_write(&my_servo3, limit_angle(Angle));
}
void Servo_Angle4(int Angle){//P22-左后
    servo_write(&my_servo4, limit_angle(Angle));
}

void Action_relaxed_getdowm(void)//放松躺下
{
	Servo_Angle1(20 + fix_1);//对称安装的舵机会造成同一侧相位相反（1-2,3-4，将1-3方向默认为正向角度）
	Servo_Angle2(160 + fix_2);
	Delay_ms(150);
	Servo_Angle3(160 + fix_3);
	Servo_Angle4(20 + fix_4);
}

void Action_upright(void)//站立
{
	Servo_Angle1(90 + fix_1);
	Servo_Angle2(90 + fix_2);
	Delay_ms(150);
	Servo_Angle3(90 + fix_3);
	Servo_Angle4(90 + fix_4);
}

void Action_getdowm(void)//趴下
{
	Servo_Angle1(20 + fix_1);
	Servo_Angle2(160 + fix_2);
	Delay_ms(150);
	Servo_Angle3(20 + fix_3);
	Servo_Angle4(160 + fix_4);
}

void Action_sit(void)//坐下
{
	Servo_Angle1(90 + fix_1);
	Servo_Angle2(90 + fix_2);
	Delay_ms(150);
	Servo_Angle3(20 + fix_3);
	Servo_Angle4(160 + fix_4);
}
void Action_waving(void)//招手：支撑腿到位后循环挥动左前腿，直到停止或切换动作
{
	// 先摆好支撑姿态，避免挥手过程中其他舵机突然动作
	Servo_Angle2(90 + fix_2);
	Servo_Angle3(45 + fix_3);
	Servo_Angle4(135 + fix_4);
	Delay_ms(150);   // 等待支撑腿到位 150ms

	while (Action_Mode == 9) {
		for (int i = 0; i <= 45; i++) {
			Servo_Angle1(i + fix_1);
			Delay_ms(10);   // 每步 10ms，让舵机跟得上
			action_ctrl_sync();
			if (Action_Mode != 9)
				return;
		}
		for (int i = 45; i >= 0; i--) {
			Servo_Angle1(i + fix_1);
			Delay_ms(10);
			action_ctrl_sync();
			if (Action_Mode != 9)
				return;
		}
	}
}
void Action_Swing(void)//摇摆
{
	while(Action_Mode==8)
	{
		for(uint8_t i=30;i<150;i++)
		{
			Servo_Angle1(i + fix_1);
			Servo_Angle2(180 - i + fix_2);   // 2 号舵机与 1 号对称安装
			Servo_Angle3(i + fix_3);
			Servo_Angle4(180 - i + fix_4);   // 4 号舵机与 3 号对称安装
			Delay_ms(SwingDelay);
			action_ctrl_sync();
			if(Action_Mode!=8)break;
		}
		for(uint8_t i=150;i>30;i--)
		{
			Servo_Angle1(i + fix_1);
			Servo_Angle2(180 - i + fix_2);
			Servo_Angle3(i + fix_3);
			Servo_Angle4(180 - i + fix_4);
			Delay_ms(SwingDelay);
			action_ctrl_sync();
			if(Action_Mode!=8)break;
		}
		action_ctrl_sync();
		if(Action_Mode!=8)break;
	}
}

/*
 * 前进/后退线性插值步态：
 * center 为标准中位 90 度，四路摆幅 45 度；
 * 2、4 号舵机与 1、3 号对称安装，方向已按镜像换算：
 * 1、2 号向前减小，3、4 号向前增大；
 * gait_to 在 SpeedDelay 时间内每 10ms 线性插值一步，四路平滑变化，
 * 输出时统一加上 fix_1~fix_4 偏差。
 */
static const uint8_t gait_center[4] = {90, 90, 90, 90};
static const int8_t gait_dir[4] = {-1, -1, 1, 1};
static const uint8_t gait_amp[4] = {45, 45, 45, 45};
static int8_t gait_phase[4];   // 四腿当前位置：-1 后摆，0 中位，1 前摆

/*
 * 平滑移动四路舵机到目标相位。
 * p1~p4：目标相位，取值 -1/0/1；mode：当前动作编号；
 * 返回 true 表示动作完成，false 表示 Action_Mode 改变被中途打断。
 */
static bool gait_to(int8_t p1, int8_t p2, int8_t p3, int8_t p4, uint16_t mode)
{
	int8_t target[4] = {p1, p2, p3, p4};
	int8_t from[4];
	uint16_t steps = SpeedDelay / 10;

	if (steps == 0)
		steps = 1;

	for (uint8_t i = 0; i < 4; i++)
		from[i] = gait_phase[i];

	for (uint16_t step = 1; step <= steps; step++) {
		int32_t t = (int32_t)step * 100 / steps;
		int angle[4];

		for (uint8_t i = 0; i < 4; i++) {
			int32_t phase100 = from[i] * 100 + (target[i] - from[i]) * t;
			angle[i] = gait_center[i] + (int)(phase100 * gait_dir[i] * gait_amp[i] / 100);
		}
		Servo_Angle1(angle[0] + fix_1);
		Servo_Angle2(angle[1] + fix_2);
		Servo_Angle3(angle[2] + fix_3);
		Servo_Angle4(angle[3] + fix_4);
		Delay_ms(10);   // 10ms 一步，SpeedDelay=200ms 时一共 20 步
		action_ctrl_sync();
		if (Action_Mode != mode)
			return false;
	}

	for (uint8_t i = 0; i < 4; i++)
		gait_phase[i] = target[i];
	return true;
}

/* 前进：8 步相位顺序，使用线性插值平滑执行 */
void Action_advance(void)//前进
{

	for (uint8_t i = 0; i < 4; i++)
		gait_phase[i] = 0;

	while (Action_Mode == 4) {
		if (!gait_to(1, 0, 0, 1, 4)) break;    // 对角腿 1、4 向前摆
		if (!gait_to(1, 1, 1, 1, 4)) break;    // 对角腿 2、3 向前摆
		if (!gait_to(0, 1, 1, 0, 4)) break;    // 1、4 落回中位
		if (!gait_to(0, 0, 0, 0, 4)) break;    // 2、3 落回中位
		if (!gait_to(0, -1, -1, 0, 4)) break;  // 2、3 向后摆
		if (!gait_to(-1, -1, -1, -1, 4)) break;// 1、4 向后摆
		if (!gait_to(-1, 0, 0, -1, 4)) break;  // 2、3 回到中位
		if (!gait_to(0, 0, 0, 0, 4)) break;    // 1、4 回到中位
	}
}

void Action_back(void)//后退
{

	for (uint8_t i = 0; i < 4; i++)
		gait_phase[i] = 0;

	while (Action_Mode == 5) {
		if (!gait_to(-1, 0, 0, -1, 5)) break;  // 1、4 向后摆
		if (!gait_to(-1, -1, -1, -1, 5)) break;// 2、3 向后摆
		if (!gait_to(0, -1, -1, 0, 5)) break;  // 1、4 回到中位
		if (!gait_to(0, 0, 0, 0, 5)) break;    // 2、3 回到中位
		if (!gait_to(0, 1, 1, 0, 5)) break;    // 2、3 向前摆
		if (!gait_to(1, 1, 1, 1, 5)) break;    // 1、4 向前摆
		if (!gait_to(1, 0, 0, 1, 5)) break;    // 2、3 回到中位
		if (!gait_to(0, 0, 0, 0, 5)) break;    // 1、4 回到中位
	}
}

void Action_Lrotation(void)//向左旋转
{
	while(Action_Mode==6)
	{
		Servo_Angle1(135 + fix_1);
		Servo_Angle4(135 + fix_4);   // 4 号镜像：180 - 45 = 135
		Delay_ms(SpeedDelay);
		action_ctrl_sync();
		if(Action_Mode!=6)break;
		Servo_Angle2(45 + fix_2);    // 2 号镜像：180 - 135 = 45
		Servo_Angle3(45 + fix_3);
		Delay_ms(SpeedDelay);
		action_ctrl_sync();
		if(Action_Mode!=6)break;
		Servo_Angle1(90 + fix_1);
		Servo_Angle4(90 + fix_4);
		Delay_ms(SpeedDelay);
		action_ctrl_sync();
		if(Action_Mode!=6)break;
		Servo_Angle2(90 + fix_2);
		Servo_Angle3(90 + fix_3);
		Delay_ms(SpeedDelay);
		action_ctrl_sync();
		if(Action_Mode!=6)break;
	}
}

void Action_Rrotation(void)//向右旋转
{
	while(Action_Mode==7)
	{
		Servo_Angle1(45 + fix_1);
		Servo_Angle4(45 + fix_4);    // 4 号镜像：180 - 135 = 45
		Delay_ms(SpeedDelay);
		action_ctrl_sync();
		if(Action_Mode!=7)break;
		Servo_Angle2(135 + fix_2);   // 2 号镜像：180 - 45 = 135
		Servo_Angle3(135 + fix_3);
		Delay_ms(SpeedDelay);
		action_ctrl_sync();
		if(Action_Mode!=7)break;
		Servo_Angle1(90 + fix_1);
		Servo_Angle4(90 + fix_4);
		Delay_ms(SpeedDelay);
		action_ctrl_sync();
		if(Action_Mode!=7)break;
		Servo_Angle2(90 + fix_2);
		Servo_Angle3(90 + fix_3);
		Delay_ms(SpeedDelay);
		action_ctrl_sync();
		if(Action_Mode!=7)break;
	}
}

/*
 * 执行一次动作命令。
 * 所有动作执行完成后关闭 PWM 输出，直到下次调用动作或 set_angle 时自动恢复。
 */
void Action_Process(uint16_t mode)
{
	if (mode == ACTION_MODE_STOP) {
		servo_stop_all();
		return;
	}
	if (mode > 9) {
		return;
	}

	// 每次新动作开始前同步偏差缓存并恢复输出，保证使用最新校准值
	servo_calib_sync();
	servo_resume();
	action_ctrl_sync();
	uint16_t seq = Action_Seq;

	if (mode == 0) {
		Action_relaxed_getdowm();
	} else if (mode == 1) {
		Action_sit();
	} else if (mode == 2) {
		Action_upright();
	} else if (mode == 3) {
		Action_getdowm();
	} else if (mode == 4) {
		Action_advance();
	} else if (mode == 5) {
		Action_back();
	} else if (mode == 6) {
		Action_Lrotation();
	} else if (mode == 7) {
		Action_Rrotation();
	} else if (mode == 8) {
		Action_Swing();
	} else if (mode == 9) {
		Action_waving();
	}

	// 静态动作先保持 1500ms 让舵机到位，再关闭 PWM；等待期间有新命令则直接交给主循环
	if (mode <= 3) {
		for (uint8_t i = 0; i < 75; i++) {
			rtos_delay_milliseconds(20);   // 20ms * 75 = 1500ms
			action_ctrl_sync();
			if (Action_Mode != mode || Action_Seq != seq) {
				return;
			}
		}
		action_ctrl_sync();
		if (Action_Mode == mode && Action_Seq == seq) {
			servo_stop_all();
		}
		return;
	}

	// 连续动作被新命令打断：如果新模式是停止，关闭 PWM；切换其他动作则由主循环继续
	action_ctrl_sync();
	if (Action_Mode == ACTION_MODE_STOP) {
		servo_stop_all();
	}
}
