set(incs
    .
    model
    model/edge-impulse-sdk
    model/edge-impulse-sdk/porting
)

set(srcs
    ap_main.c
    es8311.c
    local_asr.cpp
    asr_model.cpp
    ei_porting.cpp
)

# Edge Impulse SDK 源文件：启用 CMSIS DSP/NN 加速，跳过其他平台 porting 层
file(GLOB_RECURSE ei_srcs RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
    "model/edge-impulse-sdk/*.cpp"
    "model/edge-impulse-sdk/*.cc"
)
list(FILTER ei_srcs EXCLUDE REGEX "^model/edge-impulse-sdk/porting/")

# CMSIS DSP 和 CMSIS NN 源文件（FFT 和卷积加速）
foreach(cmsis_dir
    CMSIS/DSP/Source/TransformFunctions
    CMSIS/DSP/Source/CommonTables
    CMSIS/DSP/Source/BasicMathFunctions
    CMSIS/DSP/Source/ComplexMathFunctions
    CMSIS/DSP/Source/FastMathFunctions
    CMSIS/DSP/Source/SupportFunctions
    CMSIS/DSP/Source/MatrixFunctions
    CMSIS/DSP/Source/StatisticsFunctions
    CMSIS/NN/Source
)
    file(GLOB_RECURSE cmsis_srcs RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
        "model/edge-impulse-sdk/${cmsis_dir}/*.c"
    )
    list(APPEND ei_srcs ${cmsis_srcs})
endforeach()

list(APPEND ei_srcs
    model/edge-impulse-sdk/tensorflow/lite/c/common.c
    model/tflite-model/tflite_learn_973059_3_compiled.cpp
)

set(priv_req
    driver
)

armino_component_register(
    SRCS "${srcs}" "${ei_srcs}"
    INCLUDE_DIRS "${incs}"
    PRIV_REQUIRES "${priv_req}"
)

# 启用 CMSIS DSP/NN，FFT 和卷积使用 ARM 优化实现
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    EI_CLASSIFIER_TFLITE_ENABLE_CMSIS_NN=1
    ARM_MATH_LOOPUNROLL=1
)

# 第三方 SDK 未按 -Werror 编写，关闭告警转错误；Armino 日志宏参数为 char*，忽略字符串常量告警
# -O2 覆盖全局 -Os，加快 FFT 和 TFLite 推理速度
target_compile_options(${COMPONENT_LIB} PRIVATE
    -O2
    -Wno-error
    -Wno-write-strings
)
