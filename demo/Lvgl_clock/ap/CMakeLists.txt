set(incs
    .
    ui
)

set(srcs
    ap_main.c
    tft_lcd.c
    lv_port.c
    shore_cmd.c
    net_time.c
    ${ARMINO_PATH}/components/app/time/time.c
    ${ARMINO_PATH}/components/app/time/ntp.c
    ui/shore_ui.c
    ui/scene.c
    ui/coast.c
    ui/timeline.c
    ui/model.c
    ui/paint.c
    ui/palette.c
    ui/fonts/shore_f12.c
    ui/fonts/shore_f14.c
    ui/fonts/shore_f16.c
    ui/fonts/shore_f18.c
    ui/fonts/shore_f22.c
    ui/fonts/shore_f26.c
    ui/fonts/shore_f30.c
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES lvgl bk_cli bk_wifi bk_wifi_driver bk_netif lwip_intf_v2_1 easy_flash app
)

target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
