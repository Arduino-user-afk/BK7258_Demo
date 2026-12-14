set(incs .)
set(srcs ap_main.c Timer_handle.c ws2812.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES driver bk7258_ap
)