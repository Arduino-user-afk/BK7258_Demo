#ifndef EMOTION_CONFIG_H
#define EMOTION_CONFIG_H

#include <stdint.h>
#include <common/bk_err.h>

// 表情编号 0~5，6 表示 NTP 时钟界面
extern volatile uint16_t Face_Mode;

void Face_Config(void);

/* 确保 OLED 已初始化，供表情和时钟模块共用 */
bk_err_t emotion_oled_ready(void);

/* OLED 显存和 I2C 刷新互斥锁，避免表情和时钟同时绘制 */
void emotion_oled_lock(void);
void emotion_oled_unlock(void);

#endif
