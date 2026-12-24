set(incs
    .
    Audio_Player
    SD_Card
    OLED
    UI
    Spectrum
    Web_Control
)
set(srcs
    ap_main.c
    Audio_Player/audio_player.c
    Audio_Player/es8311.c
    SD_Card/sd_card_spi.c
    OLED/oled.c
    OLED/OLED_Data.c
    OLED/font_cn.c
    OLED/font_cn_data.c
    UI/music_ui.c
    Spectrum/spectrum.c
    Web_Control/music_web.c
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
    app
    bk_vfs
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
