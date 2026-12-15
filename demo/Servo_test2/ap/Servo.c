/*
 * 舵机驱动实现，支持两种输出模式，接口完全一致。
 *
 * SERVO_SW（默认）：GPIO + 硬件定时器生成软件 PWM。
 *   每个 20ms 周期开头把各路拉高，到点后拉低；中断按“下一条边沿”调度，
 *   一个周期只有 5~6 次中断。各通道脉宽完全独立。
 *
 * SERVO_HW：片上 PWM 外设。
 *   只用寄存器和中断资源，但 BK7258 每 6 路 PWM 被分成 3 对，
 *   同一对共用一个比较寄存器（PWM0/1、PWM2/3、PWM4/5 各一对），
 *   所以四路舵机放在 P22~P25 上只有两路可独立控制——这也是默认选软件模式的原因。
 */

#include "Servo.h"

#include <driver/pwm.h>
#include <driver/timer.h>
#include <driver/gpio.h>
#include <gpio_driver.h>
#include <gpio_ll.h>
#include <os/os.h>

// 引脚分配集中在本工程的配置里，驱动和 SDK 共用同一份定义
#include "usr_gpio_cfg.h"

// TIMER_ID0 被 SDK 作为 us 定时器保留，软件模式用 TIMER_ID5
#define SERVO_TIMER_ID  TIMER_ID5
#define SERVO_CYCLE_US  20000   // 20ms 周期，即 50Hz
#define SERVO_PSC       25      // 硬件 PWM：26MHz / (25+1) = 1MHz，1 计数 = 1us

// 引脚到通道的映射，与 usr_gpio_cfg.h 中定义的引脚保持一致
typedef struct {
    gpio_id_t pin;
    uint8_t channel;
} servo_pin_map_t;

static const servo_pin_map_t s_pin_map[SERVO_MAX_CHANNELS] = {
    {SERVO_PWM0_PIN, 0},  {SERVO_PWM1_PIN, 1},  {SERVO_PWM2_PIN, 2},
    {SERVO_PWM3_PIN, 3},  {SERVO_PWM4_PIN, 4},  {SERVO_PWM5_PIN, 5},
    {SERVO_PWM6_PIN, 6},  {SERVO_PWM7_PIN, 7},  {SERVO_PWM8_PIN, 8},
    {SERVO_PWM9_PIN, 9},  {SERVO_PWM10_PIN, 10}, {SERVO_PWM11_PIN, 11},
};

static gpio_hw_t *s_gpio = (gpio_hw_t *)GPIO_LL_REG_BASE;

// 当前输出模式，默认软件 PWM
static servo_mode_t s_mode = SERVO_SW;

// 软件模式：每路占用的引脚，未连接时为 GPIO_NUM
static gpio_id_t s_pin[SERVO_MAX_CHANNELS];
// 软件模式：目标脉宽，单位 us，在周期开始时装载
static volatile uint32_t s_pulse[SERVO_MAX_CHANNELS];
// 软件模式：本周期内剩余的高电平时间，单位 us
static volatile uint32_t s_left[SERVO_MAX_CHANNELS];
// 软件模式：本周期已走过的时间，以及本次中断安排的时间间隔，单位 us
static volatile uint32_t s_elapsed;
static volatile uint32_t s_delta;

// 两种模式共用：通道占用者，防止两个实例抢同一路输出
static servo_t *s_owner[SERVO_MAX_CHANNELS];
// 软件模式的定时器是否已启动
static bool s_started;

/* ---------- 内部工具 ---------- */

// 查表把引脚换成通道号，引脚不在映射表里时返回 -1
static int servo_find_channel(gpio_id_t pin)
{
    for (uint8_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
        if (s_pin_map[i].pin == pin) {
            return s_pin_map[i].channel;
        }
    }
    return -1;
}

// 是否有通道正在输出，切换模式前必须全部释放
static bool servo_any_active(void)
{
    for (uint8_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
        if (s_owner[i] != NULL) {
            return true;
        }
    }
    return false;
}

/* ---------- 软件 PWM 模式 ---------- */

static void servo_schedule(void);

/*
 * 定时器中断：推进时间，把到点的通道拉低，周期结束时重新装载并拉高。
 * 只做寄存器写，不能在这里调用任何可能阻塞的接口。
 */
static void servo_isr(timer_id_t id)
{
    (void)id;

    uint32_t delta = s_delta;
    s_elapsed += delta;

    for (uint32_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
        if (s_left[i] == 0) {
            continue;
        }
        if (s_left[i] <= delta) {
            s_left[i] = 0;
            gpio_ll_set_output_value(s_gpio, s_pin[i], 0);
        } else {
            s_left[i] -= delta;
        }
    }

    // 一个 20ms 周期走完，按最新脉宽重新开始，保证每路都是独立的占空比
    if (s_elapsed >= SERVO_CYCLE_US) {
        s_elapsed = 0;
        for (uint32_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
            uint32_t pulse = s_pulse[i];

            if (s_pin[i] == GPIO_NUM || pulse == 0) {
                s_left[i] = 0;
                continue;
            }
            s_left[i] = pulse;
            gpio_ll_set_output_value(s_gpio, s_pin[i], 1);
        }
    }

    servo_schedule();
}

/*
 * 安排下一次中断：取“最近一条还没拉低的边沿”，
 * 没有活动通道时就等到本周期结束。
 */
static void servo_schedule(void)
{
    uint32_t next = SERVO_CYCLE_US - s_elapsed;

    for (uint32_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
        if (s_left[i] != 0 && s_left[i] < next) {
            next = s_left[i];
        }
    }
    if (next == 0) {
        next = 1;   // 间隔不能为 0，否则定时器不会产生中断
    }

    s_delta = next;
    bk_timer_delay_with_callback(SERVO_TIMER_ID, next, servo_isr);
}

// 启动软件 PWM 引擎，从周期起点开始，第一次中断即装载所有通道
static bk_err_t servo_engine_start(void)
{
    bk_err_t ret = bk_gpio_driver_init();
    if (ret != BK_OK) {
        return ret;
    }

    ret = bk_timer_driver_init();
    if (ret != BK_OK) {
        return ret;
    }

    s_elapsed = SERVO_CYCLE_US;   // 让第一次中断立刻进入“新周期”
    s_delta = 1;
    s_started = true;
    bk_timer_delay_with_callback(SERVO_TIMER_ID, 1, servo_isr);
    return BK_OK;
}

// 引脚配置为普通推挽输出，初始低电平，避免上电瞬间抖动
static bk_err_t servo_pin_init(gpio_id_t pin)
{
    const gpio_config_t cfg = {
        .io_mode = GPIO_OUTPUT_ENABLE,
        .pull_mode = GPIO_PULL_DISABLE,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };
    bk_err_t ret;

    gpio_ll_set_output_value(s_gpio, pin, 0);
    gpio_ll_second_function_enable(s_gpio, pin, 0);

    ret = gpio_dev_unmap(pin);
    if (ret != BK_OK) {
        return ret;
    }

    ret = bk_gpio_set_config(pin, &cfg);
    if (ret != BK_OK) {
        return ret;
    }

    gpio_ll_set_output_value(s_gpio, pin, 0);
    return bk_gpio_enable_output(pin);
}

/* ---------- 硬件 PWM 模式 ---------- */

// 初始化通道并启动输出；失败时不留半初始化状态
static bk_err_t servo_hw_attach(servo_t *servo, uint8_t channel)
{
    pwm_init_config_t cfg = PWM_DEFAULT_PWM_CONFIG();
    bk_err_t ret;

    ret = bk_pwm_driver_init();
    if (ret != BK_OK) {
        return ret;
    }

    cfg.period_cycle = SERVO_CYCLE_US;
    cfg.duty_cycle = servo->pulse_us;
    cfg.psc = SERVO_PSC;

    ret = bk_pwm_init(channel, &cfg);
    if (ret != BK_OK) {
        return ret;
    }

    ret = bk_pwm_start(channel);
    if (ret != BK_OK) {
        bk_pwm_deinit(channel);
        return ret;
    }
    return BK_OK;
}

// 只改占空比，周期保持不变
static bk_err_t servo_hw_write(servo_t *servo)
{
    pwm_period_duty_config_t cfg = {0};

    cfg.period_cycle = SERVO_CYCLE_US;
    cfg.duty_cycle = servo->pulse_us;
    cfg.psc = SERVO_PSC;
    return bk_pwm_set_period_duty(servo->channel, &cfg);
}

/* ---------- 对外接口 ---------- */

bk_err_t servo_set_mode(servo_mode_t mode)
{
    if (mode != SERVO_SW && mode != SERVO_HW) {
        return BK_ERR_PARAM;
    }
    // 切换模式会让已输出的通道失去驱动，必须先全部释放
    if (servo_any_active()) {
        return BK_ERR_BUSY;
    }

    s_mode = mode;
    return BK_OK;
}

servo_mode_t servo_get_mode(void)
{
    return s_mode;
}

/*
 * 复位实例字段，只清软件状态、不碰硬件，因此任何时刻调用都安全。
 */
void servo_init(servo_t *servo)
{
    if (servo == NULL) {
        return;
    }

    servo->pin = GPIO_NUM;                       // GPIO_NUM 表示未占用引脚
    servo->pulse_us = SERVO_DEFAULT_PULSE_US;    // 上电停在 1500us，即 90 度
    servo->min_us = SERVO_MIN_PULSE_US;
    servo->max_us = SERVO_MAX_PULSE_US;
    servo->channel = UINT8_MAX;
    servo->initialized = true;
    servo->active = false;
}

bk_err_t servo_attach(servo_t *servo, gpio_id_t pin)
{
    return servo_attach_range(servo, pin, SERVO_MIN_PULSE_US, SERVO_MAX_PULSE_US);
}

/*
 * 占用引脚并开始输出 50Hz 波形。
 * 若实例已经占着别的引脚，先 detach 再重新绑定，避免一个实例占两路。
 */
bk_err_t servo_attach_range(servo_t *servo, gpio_id_t pin, uint16_t min_us, uint16_t max_us)
{
    if (servo == NULL) {
        return BK_ERR_NULL_PARAM;
    }
    if (!servo->initialized) {
        return BK_ERR_NOT_INIT;
    }
    // max_us 必须小于一个周期 20000us，否则高电平会顶掉整个周期
    if (min_us == 0 || min_us >= max_us || max_us >= SERVO_CYCLE_US) {
        return BK_ERR_PARAM;
    }

    int channel = servo_find_channel(pin);
    if (channel < 0) {
        return BK_ERR_NOT_SUPPORT;
    }
    if (s_owner[channel] != NULL && s_owner[channel] != servo) {
        return BK_ERR_BUSY;
    }

    // 已占着同一引脚：只更新脉宽范围，不用重新配置引脚
    if (servo->active && servo->channel == channel) {
        servo->min_us = min_us;
        servo->max_us = max_us;
        if (servo->pulse_us < min_us) {
            servo->pulse_us = min_us;
        } else if (servo->pulse_us > max_us) {
            servo->pulse_us = max_us;
        }
        if (s_mode == SERVO_HW) {
            return servo_hw_write(servo);
        }
        s_pulse[channel] = servo->pulse_us;
        return BK_OK;
    }

    // 换引脚：先释放旧通道，失败就不继续，避免两路同时输出
    if (servo->active && servo->channel != channel) {
        bk_err_t ret = servo_detach(servo);
        if (ret != BK_OK) {
            return ret;
        }
    }

    servo->min_us = min_us;
    servo->max_us = max_us;
    if (servo->pulse_us < min_us) {
        servo->pulse_us = min_us;
    } else if (servo->pulse_us > max_us) {
        servo->pulse_us = max_us;
    }

    bk_err_t ret;

    if (s_mode == SERVO_HW) {
        ret = servo_hw_attach(servo, (uint8_t)channel);
        if (ret != BK_OK) {
            return ret;
        }
    } else {
        if (!s_started) {
            ret = servo_engine_start();
            if (ret != BK_OK) {
                return ret;
            }
        }

        ret = servo_pin_init(pin);
        if (ret != BK_OK) {
            return ret;
        }

        s_pin[channel] = pin;
        s_pulse[channel] = servo->pulse_us;
    }

    servo->pin = pin;
    servo->channel = (uint8_t)channel;
    s_owner[channel] = servo;
    servo->active = true;
    return BK_OK;
}

/*
 * 释放通道，引脚拉低后恢复未连接状态。
 * 重复调用安全：未连接时直接返回 BK_OK。
 */
bk_err_t servo_detach(servo_t *servo)
{
    if (servo == NULL) {
        return BK_ERR_NULL_PARAM;
    }
    if (!servo->initialized) {
        return BK_ERR_NOT_INIT;
    }
    if (!servo->active) {
        return BK_OK;
    }

    uint8_t channel = servo->channel;

    if (s_mode == SERVO_HW) {
        bk_err_t ret = bk_pwm_deinit(channel);
        if (ret != BK_OK) {
            return ret;
        }
    } else {
        // 先停掉脉宽，再改电平，避免中断里又把引脚拉高
        s_pulse[channel] = 0;
        s_left[channel] = 0;
        gpio_ll_set_output_value(s_gpio, s_pin[channel], 0);
        s_pin[channel] = GPIO_NUM;
    }

    s_owner[channel] = NULL;
    servo->active = false;
    servo->channel = UINT8_MAX;
    servo->pin = GPIO_NUM;
    return BK_OK;
}

/*
 * 按角度设置。
 * 小于 500 的值当角度处理，否则当微秒脉宽处理，两种写法共用同一个入口。
 */
bk_err_t servo_write(servo_t *servo, int value)
{
    if (servo == NULL) {
        return BK_ERR_NULL_PARAM;
    }
    if (!servo->initialized) {
        return BK_ERR_NOT_INIT;
    }

    if (value < (int)SERVO_MIN_PULSE_US) {
        // 角度越界直接钳位，避免算出超出舵机行程的脉宽
        if (value < 0) {
            value = 0;
        } else if (value > 180) {
            value = 180;
        }
        value = servo->min_us + ((servo->max_us - servo->min_us) * value) / 180;
    }
    return servo_write_microseconds(servo, value);
}

/*
 * 直接设置脉宽，单位 us。
 * 软件模式在下一个 20ms 周期开始时生效，不会打断当前脉冲；
 * 硬件模式立即更新比较值。
 */
bk_err_t servo_write_microseconds(servo_t *servo, int pulse_us)
{
    if (servo == NULL) {
        return BK_ERR_NULL_PARAM;
    }
    if (!servo->initialized) {
        return BK_ERR_NOT_INIT;
    }

    if (pulse_us < servo->min_us) {
        pulse_us = servo->min_us;
    } else if (pulse_us > servo->max_us) {
        pulse_us = servo->max_us;
    }
    servo->pulse_us = (uint32_t)pulse_us;

    if (!servo->active) {
        return BK_OK;
    }

    if (s_mode == SERVO_HW) {
        return servo_hw_write(servo);
    }

    s_pulse[servo->channel] = servo->pulse_us;
    return BK_OK;
}

/* 由脉宽反算角度，未连接或范围非法时返回 0 */
int servo_read(const servo_t *servo)
{
    if (servo == NULL || !servo->initialized || servo->max_us == servo->min_us) {
        return 0;
    }

    return (int)((servo->pulse_us - servo->min_us) * 180U / (servo->max_us - servo->min_us));
}

/* 读取当前脉宽，未连接时返回 0 */
int servo_read_microseconds(const servo_t *servo)
{
    if (servo == NULL || !servo->initialized) {
        return 0;
    }
    return (int)servo->pulse_us;
}

bool servo_attached(const servo_t *servo)
{
    return servo != NULL && servo->initialized && servo->active;
}
