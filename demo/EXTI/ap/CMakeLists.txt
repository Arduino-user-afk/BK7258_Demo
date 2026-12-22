set(incs .)
set(srcs ap_main.c key_scan.c exti.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES driver bk7258_ap
)