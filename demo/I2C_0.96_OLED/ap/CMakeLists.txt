set(incs .)
set(srcs ap_main.c oled.c OLED_Data.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES driver
)