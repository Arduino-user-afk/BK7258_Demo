set(incs .)
set(srcs ap_main.c Servo.c)

armino_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS "${incs}"
)