#include "key_scan.h"

#include <driver/gpio.h>
#include <os/os.h>

#include "gpio_driver.h"
#include "ws2812.h"

#define KEY_DEBOUNCE_MS 20//软件消抖时间
#define KEY_POLL_MS     10//按键扫描时间

static bk_err_t key_configure(gpio_id_t pin)//配置按键GPIO为输入模式
{
    const gpio_config_t config = {
        .io_mode = GPIO_INPUT_ENABLE,
        .pull_mode = GPIO_PULL_UP_EN,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };
    bk_err_t ret = gpio_dev_unmap(pin);//取消GPIO复用
    if (ret != BK_OK) {//取消复用失败
        return ret;
    }

    return bk_gpio_set_config(pin, &config);//设置GPIO配置
}

bk_err_t key_scan_init(void)
{
    bk_err_t ret = bk_gpio_driver_init();
    if (ret != BK_OK) {
        return ret;
    }

    const gpio_id_t pins[3] = {GPIO_17, GPIO_16, GPIO_14};
    for (uint32_t i = 0; i < 3; i++) {
        ret = key_configure(pins[i]);
        if (ret != BK_OK) {
            return ret;
        }
    }

    return BK_OK;
}

static void key_wait_for_release(gpio_id_t pin)//等待按键释放,松手检测
{
    while (1) {
        while (!bk_gpio_get_input(pin)) {
            rtos_delay_milliseconds(KEY_POLL_MS);
        }

        rtos_delay_milliseconds(KEY_DEBOUNCE_MS);
        if (bk_gpio_get_input(pin)) {
            return;
        }
    }
    
}

static bk_err_t key_set_color(gpio_id_t pin, uint8_t red, uint8_t green, uint8_t blue)//按键按下时设置LED颜色
{
    rtos_delay_milliseconds(KEY_DEBOUNCE_MS);
    if (bk_gpio_get_input(pin)) {
        return BK_OK;
    }

    bk_err_t ret = Color_LED(0, 0, 0);
    if (ret == BK_OK) {
        ret = Color_LED(red, green, blue);
    }
    key_wait_for_release(pin);
    return ret;
}



bk_err_t key_scan(void)//扫描按键状态,按下时设置LED颜色
{
    if (bk_gpio_get_input(GPIO_17) == 0) {
        return key_set_color(GPIO_17, 255, 0, 0);
    } 
    else if (bk_gpio_get_input(GPIO_16) == 0) {
        return key_set_color(GPIO_16, 0, 255, 0);
    } 
    else if (bk_gpio_get_input(GPIO_14) == 0) {
        return key_set_color(GPIO_14, 0, 0, 255);
    }

    return BK_OK;
}