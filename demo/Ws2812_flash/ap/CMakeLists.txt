set(incs .)
set(srcs ap_main.c ws2812.c uart.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES cm33 driver bk7258_ap bsp_gpio bk_cli
)
