#pragma once

#include <stdint.h>
#include <driver/uart.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 视频数据串口：
 *   使用板载 USB 串口所在的 UART0（GPIO10 RX / GPIO11 TX，即 P10/P11），
 *   8N1，921600bps。CP 侧控制台已关闭，UART0 完全交给 AP 接收视频数据。
 * PC 端直接打开板载 USB 串口（如 /dev/ttyUSB0 或 COM5）即可。
 */
#define VIDEO_UART_ID       UART_ID_0
#define VIDEO_UART_BAUD     921600
#define VIDEO_UART_RX_PIN   GPIO_10
#define VIDEO_UART_TX_PIN   GPIO_11

void video_uart_init(void);

/* 阻塞读满 len 字节，用于等待帧同步头（PC 未发数据时会一直等待） */
void video_uart_read_block(uint8_t *buf, uint32_t len);

/*
 * 带超时读取，返回实际收到的字节数；
 * 超过 timeout_ms 仍未收满时返回已收到数量（可能小于 len）。
 */
int video_uart_read_timeout(uint8_t *buf, uint32_t len, uint32_t timeout_ms);

/* 发送单字节应答（ACK/READY/NACK） */
void video_uart_send_byte(uint8_t b);

#ifdef __cplusplus
}
#endif
