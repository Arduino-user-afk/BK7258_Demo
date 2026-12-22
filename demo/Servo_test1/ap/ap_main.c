#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <driver/pwm.h>
#include <os/os.h>
#include <stdint.h>

#define TAG "Servo"

//BK7258 默认映射：PWM_CH_5 输出到 GPIO_25（板上标记 P25）
#define SERVO_PWM_CHANNEL       PWM_CH_5
#define SERVO_PWM_PSC           25//预分配系数
#define SERVO_PWM_PERIOD_US     20000//设置20ms的pwm周期，单位微秒
#define SERVO_MIN_PULSE_US      500//设置最小脉宽，单位微秒->0.5ms	 0°	    0.5 // 20
#define SERVO_MAX_PULSE_US      2500//设置最大脉宽，单位微秒->2.5ms	 180°	2.5 // 100

//将 0~180 度线性映射到 0.5~2.5ms 高电平脉宽
static uint32_t servo_angle_to_duty(int degree)
{
    if (degree < 0) {
        degree = 0;
    } else if (degree > 180) {
        degree = 180;
    }

    return SERVO_MIN_PULSE_US +
           ((SERVO_MAX_PULSE_US - SERVO_MIN_PULSE_US) * (uint32_t)degree) / 180U;
}

/* PWM 已初始化后调用此函数即可更新舵机角度。 */
static bk_err_t servo_set_angle(int degree)
{
    pwm_period_duty_config_t config = {0};

    if (degree < 0) {
        degree = 0;
    } else if (degree > 180) {
        degree = 180;
    }

    config.period_cycle = SERVO_PWM_PERIOD_US;
    config.duty_cycle = servo_angle_to_duty(degree);
    config.psc = SERVO_PWM_PSC;

    return bk_pwm_set_period_duty(SERVO_PWM_CHANNEL, &config);
}

int main(void)
{
    bk_err_t ret = bk_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "系统初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = bk_pwm_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "PWM 驱动初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    /* PWM 时钟为 26MHz；预分频 25 后计数频率为 1MHz，周期计数即微秒数。 */
    pwm_init_config_t pwm_config = PWM_DEFAULT_PWM_CONFIG();
    pwm_config.period_cycle = SERVO_PWM_PERIOD_US;
    pwm_config.duty_cycle = SERVO_MIN_PULSE_US;
    pwm_config.psc = SERVO_PWM_PSC;

    ret = bk_pwm_init(SERVO_PWM_CHANNEL, &pwm_config);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "PWM5 初始化失败，错误码=%d\r\n", ret);
        return -1;
    }

    ret = bk_pwm_start(SERVO_PWM_CHANNEL);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "PWM5 启动失败，错误码=%d\r\n", ret);
        return -1;
    }

    BK_LOGI(TAG, "舵机 PWM 已启动:P25 / 50Hz / 0~180 度\r\n");

    while (1) {
        for (int degree = 0; degree <= 180; degree += 10) {
             servo_set_angle(degree);
             rtos_delay_milliseconds(500);
        }
    }
}
