set(incs .)
set(srcs ap_main.c tft_lcd.c video_uart.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
)