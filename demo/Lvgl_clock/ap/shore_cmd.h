#pragma once

#include "ui/shore_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 注册串口命令 shore，并保存界面句柄用于在主循环中应用配置 */
void shore_cmd_init(shore_ui_t *ui);

/* 在 LVGL 主循环中调用：把串口命令提交的配置安全地应用到界面 */
void shore_cmd_poll(void);

#ifdef __cplusplus
}
#endif
