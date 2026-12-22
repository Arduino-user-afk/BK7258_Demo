set(incs .)
set(srcs
    ap_main.c
    key_scan.c
    es8311.c
    wav_recorder.c
    sd_card_spi.c
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES driver bk7258_ap bk_vfs bk_common
)
