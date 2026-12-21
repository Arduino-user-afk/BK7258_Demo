set(incs
    .
    a2dp_sink
    player
    storage
)

set(srcs
    ap_main.c
    player/bluetooth_player.c
    bt_manager.c
    es8311.c
    a2dp_sink/a2dp_sink.c
    a2dp_sink/ring_buffer_node.c
    storage/bluetooth_storage.c
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES bk_init bk_bluetooth driver easy_flash
)
