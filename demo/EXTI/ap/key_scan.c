#include "key_scan.h"

#include <driver/gpio.h>
#include <os/os.h>
#include <components/log.h>

#include "exti.h"

#define TAG "key_exti"

/* 用 GPIO 编号对应的位记录待处理事件；ISR 只记录事件，不做串口打印。 */
static volatile uint32_t s_pending_gpio_mask;//待处理的 GPIO 事件掩码
static beken_semaphore_t s_key_event_semaphore;//按键事件信号量，默认0

static void key_gpio_isr(gpio_id_t gpio_id)//按键 GPIO 中断服务函数
{
	if (gpio_id < 32) {
		s_pending_gpio_mask |= (1UL << gpio_id);//记录待处理事件，把对应 GPIO 编号的位掩码设置为 1
	}

	/* SDK 支持在中断上下文释放信号量，唤醒主任务处理日志。 */
	rtos_set_semaphore(&s_key_event_semaphore);
}

bk_err_t key_scan_init(void)//初始化按键扫描模块
{
	bk_err_t ret;

	/* 信号量最大计数为 1；多个待处理按键由位掩码分别记录。 */
	ret = rtos_init_semaphore(&s_key_event_semaphore, 1);
	if (ret != BK_OK) {
		return ret;
	}

	ret = exti_init(key_gpio_isr);
	if (ret != BK_OK) {
		rtos_deinit_semaphore(&s_key_event_semaphore);
		return ret;
	}

	return BK_OK;
}

bk_err_t key_wait_for_interrupt(void)
{
	return rtos_get_semaphore(&s_key_event_semaphore, BEKEN_WAIT_FOREVER);
}

bk_err_t key_handle_interrupt(void)
{
	uint32_t pending_gpio_mask;
	uint32_t irq_level;

	/* 短暂关中断，避免读取并清除事件位时与 GPIO ISR 同时修改掩码。 */
	irq_level = rtos_enter_critical();
	pending_gpio_mask = s_pending_gpio_mask;//读取待处理事件掩码
	s_pending_gpio_mask = 0;//清除待处理事件掩码，等待下一次变化，避免重复处理
	rtos_exit_critical(irq_level);

	if (pending_gpio_mask & (1 << GPIO_17)) {//掩码的第 17 位是不是 1
		BK_LOGI(TAG, "P17 的外部中断被触发\r\n");
	}
	if (pending_gpio_mask & (1 << GPIO_16)) {//掩码的第 16 位是不是 1
		BK_LOGI(TAG, "P16 的外部中断被触发\r\n");
	}
	if (pending_gpio_mask & (1 << GPIO_14)) {//掩码的第 14 位是不是 1
		BK_LOGI(TAG, "P14 的外部中断被触发\r\n");
	}

	return BK_OK;
}
