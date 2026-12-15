#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include "Servo.h"

#define TAG "Test"// 日志标签

static servo_t my_servo1;
static servo_t my_servo2;
static servo_t my_servo3;
static servo_t my_servo4;

int main(void)
{
    bk_init();
    servo_init(&my_servo1);
    servo_init(&my_servo2);
    servo_init(&my_servo3);
    servo_init(&my_servo4);
    servo_attach(&my_servo1, GPIO_25);//连接舵机到 GPIO_25
    servo_attach(&my_servo2, GPIO_24);//连接舵机到 GPIO_24
    servo_attach(&my_servo3, GPIO_23);//连接舵机到 GPIO_23
    servo_attach(&my_servo4, GPIO_22);//连接舵机到 GPIO_22
    BK_LOGI(TAG, "4个舵机测试启动,脉宽范围 500~2500us\r\n");
    
    while (1) {
        servo_write(&my_servo1, 180);
        servo_write(&my_servo2, 180);
        servo_write(&my_servo3, 180);
        servo_write(&my_servo4, 0);
        rtos_delay_milliseconds(1000);

        servo_write(&my_servo1, 0);
        servo_write(&my_servo2, 0);
        servo_write(&my_servo3, 0);
        servo_write(&my_servo4, 180);
        rtos_delay_milliseconds(1000);
    }
}
