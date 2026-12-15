#include "bk_private/bk_init.h"
#include "bsp_gpio.h"

int main(void)
{
    bk_init();
    bsp_gpio_init_power_master();
    /* Wi-Fi AT 由 CP SDK 自动注册；用户经 UART0 直接发 AT+WIFI... */
    return 0;
}