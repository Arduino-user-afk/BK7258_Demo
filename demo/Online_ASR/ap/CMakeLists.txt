set(incs .)
set(srcs
    ap_main.c
    asr_net.c
    vad.c
    mic.c
    es8311.c
    Inmp441.c
)

set(priv_req
    driver
    bk7258_ap
    bk_common
    bk_wifi
    bk_wifi_driver
    bk_netif
    lwip_intf_v2_1
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES "${priv_req}"
)
