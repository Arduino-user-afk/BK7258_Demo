#include "bsp_gpio.h"
#include "gpio_driver.h"

/* 打开板级 3.3 V 总电源；GPIO22 默认复用为 LCD_R4，需先解除复用。 */
bk_err_t bsp_gpio_init_power_master(void)
{
	gpio_config_t config = {
		.io_mode = GPIO_OUTPUT_ENABLE,
		.pull_mode = GPIO_PULL_DISABLE,
		.func_mode = GPIO_SECOND_FUNC_DISABLE,
	};
	bk_err_t ret;

	ret = bk_gpio_driver_init();
	if (ret != BK_OK) {
		return ret;
	}

	/* 默认引脚表中 GPIO22 被复用为 LCD_R4，先解除复用再配置为普通输出 */
	gpio_dev_unmap(BOARD_POWER_MASTER_PIN);

	ret = bk_gpio_set_config(BOARD_POWER_MASTER_PIN, &config);
	if (ret != BK_OK) {
		return ret;
	}

	return bk_gpio_set_output_high(BOARD_POWER_MASTER_PIN);
}

/* 将 GPIO6 配置为 J4 外扩 IO 电源控制脚，并以上电关闭状态初始化。 */
bk_err_t bsp_gpio_init_export_io(void)
{
	gpio_config_t config = {
		.io_mode = GPIO_OUTPUT_ENABLE,
		.pull_mode = GPIO_PULL_DISABLE,
		.func_mode = GPIO_SECOND_FUNC_DISABLE,
	};
	bk_err_t ret;

	ret = bk_gpio_driver_init();
	if (ret != BK_OK) {
		return ret;
	}

	ret = gpio_dev_unmap(BOARD_EXPORT_IO_PWR_PIN);
	if (ret != BK_OK) {
		return ret;
	}

	ret = bk_gpio_set_config(BOARD_EXPORT_IO_PWR_PIN, &config);
	if (ret != BK_OK) {
		return ret;
	}

	return bk_gpio_set_output_low(BOARD_EXPORT_IO_PWR_PIN);
}

/* 控制已完成输出配置的板级 GPIO。 */
bk_err_t board_gpio_set_high(gpio_id_t pin)
{
	return bk_gpio_set_output_high(pin);
}

bk_err_t board_gpio_set_low(gpio_id_t pin)
{
	return bk_gpio_set_output_low(pin);
}
