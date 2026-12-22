set(incs .)
set(srcs
    ap_main.c           # 入口：初始化、挂载 SD、扫描播放、按键主循环
    sd_card_spi.c       # SPI 模式 TF 卡驱动 + FatFs/VFS 文件操作
    key_scan.c          # 三按键 P17/P16/P14 非阻塞扫描
    max98357.c          # MAX98357 I2S sink（软件音量/暂停/重建 pipeline）
    audio_decoder.c     # 播放器封装：扫描根目录、播放控制、事件处理
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES driver bk7258_ap bk_vfs bk_common bk_audio_player audio_pipeline raw_stream i2s_stream media_service
)
