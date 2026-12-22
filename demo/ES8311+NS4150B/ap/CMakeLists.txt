set(incs .)
set(srcs ap_main.c es8311.c es8311_reg.c dsp.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
)