set(incs
    .
    tts/port
    tts
    tts/engine
    tts/engine/core
    tts/opt/flow_acoustic
    tts/opt/flow_speed/reuse
    tts/opt/flow_text
    tts/rt
)

set(srcs
    ap_main.cpp
    max98357.c
    tts/port/tts_kernels.cpp
    tts/engine/stream8.cpp
    tts/engine/live8.cpp
    tts/engine/text8.cpp
    tts/assets.S
)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
)

# ltvox 引擎编译开关：ARM 移植版去掉 RV32 专用内核开关
# (CH8_C3_DOT/CH8_C3_TILES/CH8_C3_MIXED/CH8_C3_RENDER_IRAM/DRAM)，统一走通用 C 路径
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    ESP_PLATFORM
    CH8_TRI_LIVE=1 CH8_FLOW_SMOOTH=1 CH8_FLOW_FIRST_VOC=1
    CH8_RING CH8_MAX_PHONES=256 CH8_DMA_FRAMES=1
    CH8_C3_FFT CH8_C3_MATH CH8_C3_NORM CH8_C3_PACK CH16_MORE
    CH8_C3_FLOW CH8_FLOW_REUSE CH8_C3_STAGED CH8_C3_WIDE
    CH8_WIDE_FRAMES=40 CH8_WIDE_BYTES=75504 CH8_VOC_WIDE
    CH8_C3_PANEL_CACHE CH8_C3_RENDER
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -O3 -fwrapv -fno-strict-aliasing -fno-delete-null-pointer-checks
    $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17 -fno-exceptions -fno-rtti>
)

set(assets "${CMAKE_CURRENT_LIST_DIR}/tts/models")
set_source_files_properties(tts/assets.S PROPERTIES
    OBJECT_DEPENDS "${assets}/u16/acoustic.shared;${assets}/u16/vocoder16.bin;${assets}/speech16.lex;${assets}/u16/01.spk;${assets}/u16/02.spk;${assets}/u16/03.spk"
)
