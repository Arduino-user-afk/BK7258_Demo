#ifndef EXTI_H
#define EXTI_H

#include <common/bk_err.h>
#include <driver/gpio_types.h>

/* 配置三个按键 GPIO，并以同一个回调注册下降沿中断。 */
bk_err_t exti_init(gpio_isr_t callback);

#endif
