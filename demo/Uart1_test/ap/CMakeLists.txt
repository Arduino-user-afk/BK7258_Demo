set(incs .)
set(srcs ap_main.c uart_test.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES bk_cli bsp_gpio
)