set(incs .)
set(srcs
    ap_main.c       # 入口：初始化 I2S 全双工并循环采集播放
    Inmp441.c       # INMP441 I2S RX 采集与 24bit->16bit 转换
    max98357.c      # MAX98357 I2S TX 输出与 16bit->32bit 打包
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES cm33 driver bk7258_ap bk_common
)
