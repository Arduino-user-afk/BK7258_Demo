#ifndef WS2812_UART_H
#define WS2812_UART_H

#include <common/bk_err.h>

/*
 * 注册 WS2812 灯效串口命令。需在 SDK 初始化并成功调用 WS2812B_Init()
 * 后执行；工程必须启用 CONFIG_CLI。通过 CP 串口操作 AP 时使用
 * ap_cmd led_flash help 查看命令格式。
 */
bk_err_t uart_cli_init(void);

#endif
