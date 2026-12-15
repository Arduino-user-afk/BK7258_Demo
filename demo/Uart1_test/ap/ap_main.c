#include "bk_private/bk_init.h"
#include <os/os.h>
#include <components/log.h>

#include "bsp_gpio.h"
#include "uart_test.h"

#define TAG "uart_test" /* UART1 使用 GPIO0/GPIO1，对应开发板 J4。 */

static void uart_test_boot_task(void *arg)
{
	/* 主系统和板级外设刚初始化完成，稍作等待再进行自动环回测试。 */
	(void)arg;
	rtos_delay_milliseconds(800);

	BK_LOGI(TAG, "=== uart_test: UART1 selftest ===\r\n");
	uart_test_print_status();

	/* 测试依赖 J4 的 TX/RX 已短接；未短接时失败不代表固件启动失败。 */
	if (uart_test_loopback() == BK_OK) {
		BK_LOGI(TAG, "boot loopback: PASS (J4 TX/RX shorted)\r\n");
	} else {
		BK_LOGW(TAG, "boot loopback: SKIP/FAIL — short J4 TX/RX then: ap_cmd uart_test loopback\r\n");
	}

	BK_LOGI(TAG, "CLI: ap_cmd uart_test status | ap_cmd uart_test send hello\r\n");
	/* 自测任务只执行一次，输出结果后主动退出。 */
	rtos_delete_thread(NULL);
}

int main(void)
{
	if (bk_init() != BK_OK) {
		BK_LOGE(TAG, "FAIL: system init\r\n");
		return -1;
	}

	/* 先开板级总电源，再配置并打开 J4 外扩 IO 电源。 */
	if (bsp_gpio_init_power_master() != BK_OK ||
	    bsp_gpio_init_export_io() != BK_OK ||
	    uart_test_power_on() != BK_OK) {
		BK_LOGE(TAG, "FAIL: board power init\r\n");
		return -1;
	}

	/* CLI 命令经 CP 调试串口输入，实际操作 AP 侧的 UART1。 */
	if (uart_test_cli_init() != BK_OK) {
		BK_LOGE(TAG, "FAIL: CLI register\r\n");
		return -1;
	}

	/* 后台执行一次环回测试，避免在 main 初始化流程中等待测试超时。 */
	if (rtos_create_thread(NULL, BEKEN_DEFAULT_WORKER_PRIORITY,
	                       "uart_boot", uart_test_boot_task, 2048, NULL) != BK_OK) {
		BK_LOGE(TAG, "FAIL: selftest thread create\r\n");
		return -1;
	}

	BK_LOGI(TAG, "READY: uart_test\r\n");
	return 0;
}