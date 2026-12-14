#include "Timer_handle.h"

#include <driver/timer.h>
#include <os/os.h>

#include "ws2812.h"

#define BLINK_TIMER_ID       TIMER_ID4
#define BLINK_INTERVAL_MS    1000

/* 由定时器 ISR 翻转；实际 WS2812 数据帧在主任务中发送。 */
static volatile bool s_led_on = true;
static beken_semaphore_t s_timer_event_semaphore;//信号量

static void blink_timer_isr(timer_id_t timer_id)
{
	(void)timer_id;

	s_led_on = !s_led_on;
	/* SDK 支持在中断上下文释放信号量，通知任务更新灯带。 */
	rtos_set_semaphore(&s_timer_event_semaphore);
}

bk_err_t Timer_handle_init(void)
{
	bk_err_t ret;

	/* 计数为 1 即可；事件未处理期间重复通知会合并，灯状态仍持续翻转。 */
	ret = rtos_init_semaphore(&s_timer_event_semaphore, 1);
	if (ret != BK_OK) {
		return ret;
	}

	ret = bk_timer_driver_init();
	if (ret != BK_OK) {
		rtos_deinit_semaphore(&s_timer_event_semaphore);
		return ret;
	}

	/* TIMER_ID4 每 500 ms 产生一次中断，形成 0.5 秒亮、0.5 秒灭。 */
	ret = bk_timer_start(BLINK_TIMER_ID, BLINK_INTERVAL_MS, blink_timer_isr);
	if (ret != BK_OK) {
		rtos_deinit_semaphore(&s_timer_event_semaphore);
		return ret;
	}

	return BK_OK;
}

bk_err_t Timer_handle_wait_and_update_led(void)
{
	bk_err_t ret = rtos_get_semaphore(&s_timer_event_semaphore, BEKEN_WAIT_FOREVER);
	if (ret != BK_OK) {
		return ret;
	}

	/* 在任务上下文读取稳定的灯状态，再发送完整 WS2812 帧。 */
	uint32_t irq_level = rtos_enter_critical();
	bool led_on = s_led_on;
	rtos_exit_critical(irq_level);

	return Color_LED(0, led_on ? 255 : 0, 0);
}