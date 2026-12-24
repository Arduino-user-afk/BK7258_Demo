set(incs
    .
    Servo
    OLED
    Show_emotion
    Web
    Web_ASR
    NTP_Clock
    Audio_Player
    SD_Card
    Spectrum
    UI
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
    Web/wifi_prov.c
    Web_ASR/pinyin_table.c
    Web_ASR/text_match.c
    NTP_Clock/ntp_clock.c
    Audio_Player/es8311.c
    Audio_Player/audio_player.c
    SD_Card/sd_card_spi.c
    OLED/font_cn.c
    OLED/font_cn_data.c
    Spectrum/spectrum.c
    UI/music_ui.c
)

# 复用 SDK 时间实现，但只由项目启动校时任务，避免非重入 NTP 被两个任务同时调用。
if (NOT CONFIG_NTP_SYNC_RTC)
    list(APPEND srcs
        ${ARMINO_PATH}/components/app/time/time.c
        ${ARMINO_PATH}/components/app/time/ntp.c
    )
endif()

# 让 SDK 的 Mbed TLS 与项目代码使用相同结构定义，并保留服务器证书。
if (COMMAND armino_build_set_property)
    armino_build_set_property(COMPILE_DEFINITIONS
        "-DMBEDTLS_SSL_KEEP_PEER_CERTIFICATE" APPEND)
endif()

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
    app
    bk_vfs
    bk_https
    psa_mbedtls
    fatfs
    media_service
    audio_pipeline
    raw_stream
    i2s_stream
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES "${priv_req}"
)
