set(incs .)
set(srcs ap_main.c key_scan.c ws2812.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES cm33 driver bk7258_ap
)