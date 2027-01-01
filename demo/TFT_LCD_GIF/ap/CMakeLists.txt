set(incs .)
set(srcs ap_main.c tft_lcd.c image_data.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
)