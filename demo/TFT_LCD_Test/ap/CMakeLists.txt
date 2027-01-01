set(incs .)
set(srcs ap_main.c tft_lcd.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
)