#ifndef SERVO_CALIBRATION_H
#define SERVO_CALIBRATION_H

#include <stdint.h>
#include <common/bk_err.h>

/*
 * 四路舵机角度偏差校准：
 *   fix_1~fix_4 对应 Servo_Angle1~4 的固定偏差，可为负数；
 *   动作函数里直接使用 Servo_AngleN(标准角度 + fix_N) 调用；
 *   偏差保存在 EasyFlash（NVS）中，掉电保存。
 */

extern volatile int16_t fix_1;
extern volatile int16_t fix_2;
extern volatile int16_t fix_3;
extern volatile int16_t fix_4;

/* 从 NVS 读取偏差，首次读取失败或未保存时使用 0 偏差 */
void servo_calib_init(void);

/* 获取当前 4 路偏差，fix 数组长度至少为 4 */
void servo_calib_get(int16_t fix[4]);

/* 保存 4 路偏差到 NVS 并立即更新 fix_1~fix_4，范围 -90~90；成功返回 BK_OK */
bk_err_t servo_calib_save(const int16_t fix[4]);

/* 将指定通道的请求角度加上偏差并限制到 0~180，返回实际输出角度 */
int servo_calib_apply(uint8_t channel, int angle);

/* 同步偏差值的 D-Cache，跨核读取 fix_1~fix_4 前调用 */
void servo_calib_sync(void);

#endif
