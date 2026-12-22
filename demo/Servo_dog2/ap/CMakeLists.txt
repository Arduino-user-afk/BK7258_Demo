set(incs
    .
    Servo
    OLED
    Show_emotion
    Web
    ASR
    Audio_input/ap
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
    ASR/asr_net.c
    ASR/pinyin_table.c
    ASR/text_match.c
    ASR/voice_control.c
    ASR/vad.c
    Audio_input/ap/mic.c
    Audio_input/ap/es8311.c
    Audio_input/ap/Inmp441.c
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
    utf8
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES "${priv_req}"
)
