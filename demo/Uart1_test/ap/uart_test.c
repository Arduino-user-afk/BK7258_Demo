// lichuang BK7258 —— J4 UART1 收发与环回验证

#include "uart_test.h"
#include "bsp_gpio.h"

#include <os/os.h>
#include <os/str.h>
#include <os/mem.h>
#include <components/log.h>
#include <driver/uart.h>
#include "bk_private/bk_uart.h"
#include "cli.h"

#define TAG "uart_test"

/* 环回使用的固定报文及最长等待时间。 */
#define LOOPBACK_PATTERN    "UART_TEST_LOOP"
#define LOOPBACK_TIMEOUT_MS 1000

/* 记录 GPIO6 外扩 IO 电源状态，避免重复上电等待。 */
static bool s_export_pwr_on = false;

bk_err_t uart_test_power_on(void)
{
	if (!s_export_pwr_on) {
		bk_err_t ret = board_gpio_set_high(BOARD_EXPORT_IO_PWR_PIN);
		if (ret != BK_OK) {
			return ret;
		}
		/* 给 J4 外设电源稳定时间，再允许 UART 收发。 */
		rtos_delay_milliseconds(50);
		s_export_pwr_on = true;
		BK_LOGI(TAG, "export IO power ON (GPIO_%d)\r\n", BOARD_EXPORT_IO_PWR_PIN);
	}
	return BK_OK;
}

static bk_err_t uart1_ensure_ready(void)
{
	uart_id_t id = UART_TEST_ID;

	/* 若 UART1 已被其他模块初始化，则保留现有配置，只确保 RX 可用。 */
	if (!bk_uart_is_in_used(id)) {
		uart_config_t cfg;

		os_memset(&cfg, 0, sizeof(cfg));
		/* J4 UART1：115200 8N1、无流控，环回轮询不使用 DMA。 */
		cfg.baud_rate = UART_TEST_BAUD;
		cfg.data_bits = UART_DATA_8_BITS;
		cfg.parity = UART_PARITY_NONE;
		cfg.stop_bits = UART_STOP_BITS_1;
		cfg.flow_ctrl = UART_FLOWCTRL_DISABLE;
		cfg.src_clk = UART_SCLK_XTAL_26M;
		cfg.rx_dma_en = UART_DMA_DISABLE;
		cfg.tx_dma_en = UART_DMA_DISABLE;

		BK_RETURN_ON_ERR(bk_uart_driver_init());
		BK_RETURN_ON_ERR(bk_uart_init(id, &cfg));
		BK_LOGI(TAG, "UART%d init %d bps\r\n", id, UART_TEST_BAUD);
	}

	BK_RETURN_ON_ERR(bk_uart_set_enable_rx(id, true));
	BK_RETURN_ON_ERR(bk_uart_enable_rx_interrupt(id));
	return BK_OK;
}

/* 环回测试前清除上一次可能遗留在硬件 RX FIFO 中的数据。 */
static void uart1_drain_hw_rx(void)
{
	uint8_t ch;

	while (uart_read_byte_ex(UART_TEST_ID, &ch) == 0) {
	}
}

/*
 * 直接从硬件 RX FIFO 读取，最多等待 timeout_ms。
 * 无数据时按 2 ms 间隔轮询；返回值是实际读到的字节数。
 */
static int uart1_read_hw_timeout(uint8_t *buf, int want, uint32_t timeout_ms)
{
	uint32_t elapsed = 0;
	int got = 0;

	while (got < want && elapsed < timeout_ms) {
		uint8_t ch;

		if (uart_read_byte_ex(UART_TEST_ID, &ch) == 0) {
			buf[got++] = ch;
		} else {
			rtos_delay_milliseconds(2);
			elapsed += 2;
		}
	}

	return got;
}

/* 通过 J4 UART1 发送字符串，自动追加 CRLF。 */
bk_err_t uart_test_send(const char *text)//分两次发送：先发正文，再发 "\r\n"
{
    int len;
    static const char crlf[] = "\r\n";

    if (!text || !text[0]) {
        return BK_ERR_PARAM;
    }

    BK_RETURN_ON_ERR(uart_test_power_on());
    BK_RETURN_ON_ERR(uart1_ensure_ready());

    len = (int)os_strlen(text);
    BK_RETURN_ON_ERR(bk_uart_write_bytes(UART_TEST_ID, text, (uint32_t)len));
    BK_RETURN_ON_ERR(bk_uart_write_bytes(UART_TEST_ID, crlf, 2));
    bk_uart_wait_tx_over(UART_TEST_ID);
    BK_LOGI(TAG, "UART1 sent %d bytes + CRLF\r\n", len);
    return BK_OK;
}

/*
 * 临时关闭软件 FIFO，直接验证 UART1 TX 到 RX 的硬件环回；
 * 无论发送成功或失败，都尝试恢复软件 FIFO。
 */
bk_err_t uart_test_loopback(void)
{
	const char *pat = LOOPBACK_PATTERN;
	uint8_t rx[32];
	int pat_len = (int)os_strlen(pat);
	int got;
	bk_err_t ret;
	bk_err_t restore_ret;

	BK_RETURN_ON_ERR(uart_test_power_on());
	BK_RETURN_ON_ERR(uart1_ensure_ready());

	ret = bk_uart_disable_sw_fifo(UART_TEST_ID);
	if (ret != BK_OK) {
		return ret;
	}
	/* 直接轮询硬件 FIFO 前先清掉旧数据，避免误判为本次回环结果。 */
	uart1_drain_hw_rx();

	os_memset(rx, 0, sizeof(rx));
	ret = bk_uart_write_bytes(UART_TEST_ID, pat, (uint32_t)pat_len);
	if (ret == BK_OK) {
		bk_uart_wait_tx_over(UART_TEST_ID);
		got = uart1_read_hw_timeout(rx, pat_len, LOOPBACK_TIMEOUT_MS);
	} else {
		got = 0;
	}

	restore_ret = bk_uart_enable_sw_fifo(UART_TEST_ID);
	if (ret != BK_OK) {
		return ret;
	}
	if (restore_ret != BK_OK) {
		return restore_ret;
	}

	if (got != pat_len) {
		BK_LOGE(TAG, "loopback timeout: got %d, expect %d\r\n", got, pat_len);
		BK_LOGE(TAG, "hint: short J4 TX/RX, 115200 8N1\r\n");
		return BK_FAIL;
	}

	if (os_memcmp(rx, pat, (uint32_t)pat_len) != 0) {
		BK_LOGE(TAG, "loopback data mismatch\r\n");
		return BK_FAIL;
	}

	BK_LOGI(TAG, "UART1 loopback PASS\r\n");
	return BK_OK;
}

/* 输出电源、UART 占用状态以及 J4 对应的 UART1 引脚信息。 */
void uart_test_print_status(void)
{
	BK_LOGI(TAG, "export_pwr=%s uart%d_in_use=%d baud=%d\r\n",
	        s_export_pwr_on ? "on" : "off",
	        UART_TEST_ID,
	        bk_uart_is_in_used(UART_TEST_ID),
	        UART_TEST_BAUD);
	BK_LOGI(TAG, "pins: TX=GPIO_0 RX=GPIO_1 (J4)\r\n");
}

/* CLI 参数格式：uart_test <status|pwr|loopback|send> [参数]。 */
static void cli_uart_test_cmd(char *pcWriteBuffer, int xWriteBufferLen, int argc, char **argv)
{
	/* CLI 响应缓冲区长度由框架管理，此回调仅写入成功/错误状态字符串。 */
	const char *msg = CLI_CMD_RSP_ERROR;

	(void)xWriteBufferLen;

	if (argc < 2) {
		goto exit;
	}

	if (os_strcmp(argv[1], "status") == 0) {
		uart_test_print_status();
		msg = CLI_CMD_RSP_SUCCEED;
	} else if (os_strcmp(argv[1], "pwr") == 0 && argc >= 3) {
		if (os_strcmp(argv[2], "on") == 0) {
			if (uart_test_power_on() == BK_OK) {
				msg = CLI_CMD_RSP_SUCCEED;
			}
		} else if (os_strcmp(argv[2], "off") == 0) {
			if (board_gpio_set_low(BOARD_EXPORT_IO_PWR_PIN) == BK_OK) {
				s_export_pwr_on = false;
				msg = CLI_CMD_RSP_SUCCEED;
			}
		}
	} else if (os_strcmp(argv[1], "loopback") == 0) {
		if (uart_test_loopback() == BK_OK) {
			msg = CLI_CMD_RSP_SUCCEED;
		}
	} else if (os_strcmp(argv[1], "send") == 0 && argc >= 3) {
		char text[128];
		uint32_t text_len = 0;
		bool too_long = false;

		/*
		 * CLI 会按空格拆分未加引号的参数。把 send 后面的参数重新用
		 * 单个空格连接，避免 "hello world" 只发送 argv[2] 中的 hello。
		 */
		for (int i = 2; i < argc; i++) {
			uint32_t separator_len = (i > 2) ? 1 : 0;
			uint32_t arg_len = (uint32_t)os_strlen(argv[i]);

			if (text_len + separator_len + arg_len >= sizeof(text)) {
				too_long = true;
				break;
			}
			if (separator_len != 0) {
				text[text_len++] = ' ';
			}
			os_memcpy(&text[text_len], argv[i], arg_len);
			text_len += arg_len;
		}

		if (too_long) {
			BK_LOGE(TAG, "send text is too long (maximum %d bytes)\r\n",
			        (int)sizeof(text) - 1);
		} else {
			text[text_len] = '\0';
			if (uart_test_send(text) == BK_OK) {
				msg = CLI_CMD_RSP_SUCCEED;
			}
		}
	}

exit:
	/* 将最终命令状态交还 CLI 框架。 */
	os_memcpy(pcWriteBuffer, msg, os_strlen(msg));
}

/* 注册 uart_test 命令组，供 CP UART0 上的 ap_cmd 转发调用。 */
static const struct cli_command s_cmds[] = {
	{"uart_test", "status | pwr on|off | loopback | send <s>", cli_uart_test_cmd},
};

int uart_test_cli_init(void)
{
	return cli_register_commands(s_cmds, sizeof(s_cmds) / sizeof(s_cmds[0]));
}