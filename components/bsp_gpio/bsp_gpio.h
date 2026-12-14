#pragma once

#include <common/bk_include.h>
#include <driver/gpio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 板级 3.3V 总电源使能脚，高有效 */
#define BOARD_POWER_MASTER_PIN GPIO_22
/* J4 外扩 IO 电源使能脚，高有效 */
#define BOARD_EXPORT_IO_PWR_PIN GPIO_6

/* 初始化 GPIO22 并打开板级 3.3 V 总电源。 */
bk_err_t bsp_gpio_init_power_master(void);
/* 将 GPIO6 配置为输出并初始化为低电平。 */
bk_err_t bsp_gpio_init_export_io(void);
/* 设置已配置 GPIO 的输出电平。 */
bk_err_t board_gpio_set_high(gpio_id_t pin);
bk_err_t board_gpio_set_low(gpio_id_t pin);

#ifdef __cplusplus
}
#endif
