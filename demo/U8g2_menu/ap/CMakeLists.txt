set(incs .)
set(srcs ap_main.c menu_draw.c key_scan.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES driver U8g2
)