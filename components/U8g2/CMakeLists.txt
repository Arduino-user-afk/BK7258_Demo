file(GLOB U8G2_C_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/clib/*.c")

armino_component_register(
    SRCS ${U8G2_C_SOURCES}
    INCLUDE_DIRS "." "clib"
)
