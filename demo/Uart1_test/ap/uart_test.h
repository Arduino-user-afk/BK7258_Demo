#pragma once

#include <common/bk_err.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UART_TEST_ID    1       /* AP UART1：开发板 J4 上的测试串口。 */
#define UART_TEST_BAUD  115200  /* 与 USB-TTL/串口工具约定的波特率。 */

/* 开启 J4 外扩 IO 电源，重复调用不会重复等待上电稳定时间。 */
bk_err_t uart_test_power_on(void);
/* 发送字符串，并自动追加 CRLF 行尾。 */
bk_err_t uart_test_send(const char *text);
/* 要求 J4 TX/RX 短接；匹配固定报文后返回 BK_OK。 */
bk_err_t uart_test_loopback(void);
/* 打印电源和 UART 状态。 */
void uart_test_print_status(void);
/* 注册 uart_test CLI 命令组。 */
int uart_test_cli_init(void);

#ifdef __cplusplus
}
#endif