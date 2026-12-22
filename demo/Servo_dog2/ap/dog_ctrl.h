#ifndef DOG_CTRL_H
#define DOG_CTRL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 动作控制、表情同步和舵机校准的统一接口，串口 CLI 与 Web 共用 */

bool dog_ctrl_set_action(uint32_t id, char *out, size_t out_size);
bool dog_ctrl_set_face(uint32_t id, char *out, size_t out_size);
bool dog_ctrl_stop(char *out, size_t out_size);
bool dog_ctrl_status(char *out, size_t out_size);
bool dog_ctrl_list(char *out, size_t out_size);
bool dog_ctrl_set_angles(const uint8_t angles[4], char *out, size_t out_size);
bool dog_ctrl_set_fix(const int16_t fix[4], char *out, size_t out_size);

/* 解析一行完整命令（dog action 4 / set_angle 90 90 90 90 / fix -1 -2 0 3 等） */
bool dog_ctrl_exec(const char *cmd, char *out, size_t out_size);

/* 获取当前动作、表情和四路校准偏差，供网页状态显示 */
void dog_ctrl_get_state(uint16_t *action, uint16_t *face, int16_t fix[4]);

#endif
