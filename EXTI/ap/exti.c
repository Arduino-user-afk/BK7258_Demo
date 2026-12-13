#include "exti.h"

#include <driver/gpio.h>

#include "gpio_driver.h"

#define BUTTON_COUNT 3

static const gpio_id_t s_button_pins[BUTTON_COUNT] = {
	GPIO_17,
	GPIO_16,
	GPIO_14,
};

static bk_err_t button_gpio_configure(gpio_id_t pin)
{
	const gpio_config_t config = {
		.io_mode = GPIO_INPUT_ENABLE,
		.pull_mode = GPIO_PULL_UP_EN,
		.func_mode = GPIO_SECOND_FUNC_DISABLE,
	};
	bk_err_t ret;

	/* 这些引脚默认复用为 LCD 信号，先解除复用再配置为按键输入。 */
	ret = gpio_dev_unmap(pin);
	if (ret != BK_OK) {
		return ret;
	}

	return bk_gpio_set_config(pin, &config);
}

static void button_interrupt_cleanup(uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		bk_gpio_disable_interrupt(s_button_pins[i]);
		bk_gpio_register_isr(s_button_pins[i], NULL);
		bk_gpio_clear_interrupt(s_button_pins[i]);
	}
}

bk_err_t exti_init(gpio_isr_t callback)
{
	bk_err_t ret;

	if (callback == NULL) {
		return BK_ERR_PARAM;
	}

	ret = bk_gpio_driver_init();
	if (ret != BK_OK) {
		return ret;
	}

	/* 先完成所有输入引脚配置，再逐个注册并打开下降沿中断。 */
	for (uint32_t i = 0; i < BUTTON_COUNT; i++) {
		ret = button_gpio_configure(s_button_pins[i]);
		if (ret != BK_OK) {
			return ret;
		}
	}

	for (uint32_t i = 0; i < BUTTON_COUNT; i++) {
		ret = bk_gpio_set_interrupt_type(s_button_pins[i], GPIO_INT_TYPE_FALLING_EDGE);
		if (ret != BK_OK) {
			button_interrupt_cleanup(i + 1);
			return ret;
		}

		ret = bk_gpio_register_isr(s_button_pins[i], callback);
		if (ret != BK_OK) {
			button_interrupt_cleanup(i + 1);
			return ret;
		}

		/* 清除初始化期间可能留下的状态，避免刚使能就处理旧中断。 */
		ret = bk_gpio_clear_interrupt(s_button_pins[i]);
		if (ret != BK_OK) {
			button_interrupt_cleanup(i + 1);
			return ret;
		}

		ret = bk_gpio_enable_interrupt(s_button_pins[i]);
		if (ret != BK_OK) {
			button_interrupt_cleanup(i + 1);
			return ret;
		}
	}

	return BK_OK;
}
