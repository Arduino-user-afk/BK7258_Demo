set(incs
    .
    Servo
    OLED
    Show_emotion
    Web
)
set(srcs
    ap_main.c
    uart_cli.c
    dog_ctrl.c
    Servo/Servo.c
    Servo/ServoDog_config.c
    Servo/calibration.c
    OLED/oled.c
    OLED/OLED_Data.c
    Show_emotion/emotion_config.c
    Web/Web_control.c
)

set(priv_req
    driver
    bk_cli
    bk7258_ap
    bk_common
    bk_wifi
    bk_wifi_driver
    bk_netif
    lwip_intf_v2_1
    easy_flash
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES "${priv_req}"
)
