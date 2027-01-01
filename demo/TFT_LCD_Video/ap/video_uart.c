/*
 * 视频数据串口驱动（AP 侧 UART2，GPIO30 RX / GPIO31 TX）。
 * 使用 SDK UART 驱动自带的软件 FIFO（CONFIG_KFIFO_SIZE=2048），
 * 接收中断把硬件 FIFO 数据搬进 kfifo，这里提供阻塞读、超时读和单字节应答。
 */

#include <components/system.h>
#include <os/os.h>
#include <os/mem.h>
#include <stdint.h>
#include <driver/uart.h>

#include "video_uart.h"

void video_uart_init(void)
{
    uart_config_t cfg;

    os_memset(&cfg, 0, sizeof(cfg));
    cfg.baud_rate = VIDEO_UART_BAUD;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_NONE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_FLOWCTRL_DISABLE;
    cfg.src_clk = UART_SCLK_XTAL_26M;
    cfg.rx_dma_en = UART_DMA_DISABLE;
    cfg.tx_dma_en = UART_DMA_DISABLE;

    bk_uart_driver_init();
    bk_uart_init(VIDEO_UART_ID, &cfg);
    bk_uart_set_enable_rx(VIDEO_UART_ID, true);
    bk_uart_enable_rx_interrupt(VIDEO_UART_ID);
}

void video_uart_read_block(uint8_t *buf, uint32_t len)
{
    uint32_t got = 0;

    while (got < len) {
        int n = bk_uart_read_bytes(VIDEO_UART_ID, buf + got, len - got, BEKEN_WAIT_FOREVER);
        if (n <= 0)
            break;
        got += (uint32_t)n;
    }
}

int video_uart_read_timeout(uint8_t *buf, uint32_t len, uint32_t timeout_ms)
{
    uint32_t got = 0;
    uint32_t t0 = rtos_get_time();

    while (got < len) {
        int n = bk_uart_read_bytes(VIDEO_UART_ID, buf + got, len - got, timeout_ms);
        if (n > 0) {
            got += (uint32_t)n;
            t0 = rtos_get_time();
            continue;
        }
        // 超时或出错：返回已收到字节数，由上层决定丢弃整帧
        if ((uint32_t)(rtos_get_time() - t0) >= timeout_ms)
            break;
    }

    return (int)got;
}

void video_uart_send_byte(uint8_t b)
{
    bk_uart_write_bytes(VIDEO_UART_ID, &b, 1);
}
