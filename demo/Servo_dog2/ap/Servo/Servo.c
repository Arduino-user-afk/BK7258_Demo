/*
 * 舵机驱动实现，支持两种输出模式，接口完全一致。
 *
 * SERVO_SW（默认）：GPIO + 硬件定时器生成软件 PWM。
 *   每个 20ms 周期开头把各路拉高，到点后拉低；中断按下一条边沿调度，
 *   各通道脉宽完全独立。
 *
 * SERVO_HW：片上 PWM 外设。
 *   只用寄存器和中断资源，但 BK7258 每 6 路 PWM 被分成 3 对，
 *   同一对共用一个比较寄存器（PWM0/1、PWM2/3、PWM4/5 各一对），
 *   所以四路舵机放在 P22~P25 上只有两路可独立控制——这也是默认选软件模式的原因。
 */

#include "Servo.h"
#include <common/bk_compiler.h>
#include <driver/int.h>
#include <driver/pwm.h>
#include <driver/timer.h>
#include <timer_ll.h>
#include <driver/gpio.h>
#include <gpio_driver.h>
#include <gpio_ll.h>
#include <spinlock.h>
#include <os/os.h>

// 引脚分配集中在本工程的配置里，驱动和 SDK 共用同一份定义
#include "usr_gpio_cfg.h"

// AP 的掩码 0x38 允许 TIMER3~5。禁止在不支持所选通道的配置下编译。
#define SERVO_TIMER_ID  TIMER_ID3
_Static_assert(CONFIG_TIMER_SUPPORT_ID_BITS & (1U << SERVO_TIMER_ID), "Servo timer unavailable on AP");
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

static timer_hw_t *const s_timer = (timer_hw_t *)TIMER_LL_REG_BASE(0);
static gpio_hw_t *s_gpio = (gpio_hw_t *)GPIO_LL_REG_BASE;

// 当前输出模式，默认软件 PWM
static servo_mode_t s_mode = SERVO_SW;

// 软件模式下仅在脉宽非零时访问对应引脚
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
static volatile bool s_started;
// 硬件模式是否被 stop_all 暂停
static volatile bool s_hw_paused;
// 每次新的舵机写入/恢复递增，用于判断等待到位期间是否来了新指令
static volatile uint32_t s_write_seq;

/*
 * 舵机专用自旋锁：只保护舵机状态。
 * 不使用全局 rtos_spin_lock，避免 WiFi/lwIP 在 CPU1 持有的全局临界区
 * 把 CPU0 的 TIMER3 中断拖住，造成脉宽抖动。
 */
static SPINLOCK_SECTION volatile spinlock_t s_lock = SPIN_LOCK_INIT;

/* ---------- 内部工具 ---------- */

// 任务上下文加锁：先关本核中断，防止同核中断重入，再拿跨核自旋锁
static uint32_t servo_lock(void)
{
    uint32_t flags = rtos_disable_int();
    spin_lock(&s_lock);
    return flags;
}

static void servo_unlock(uint32_t flags)
{
    spin_unlock(&s_lock);
    rtos_enable_int(flags);
}

static uint32_t servo_write_seq_get(void)
{
    uint32_t flags = servo_lock();
    uint32_t seq = s_write_seq;
    servo_unlock(flags);
    return seq;
}

static void servo_write_seq_advance(void)
{
    uint32_t flags = servo_lock();
    s_write_seq++;
    servo_unlock(flags);
}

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

/* 调用者已持有 s_lock 时判断是否仍有 GPIO 处于高电平脉冲。 */
static bool servo_any_high_locked(void)
{
    for (uint8_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
        if (s_owner[i] != NULL && s_left[i] != 0)
            return true;
    }
    return false;
}

/* ---------- 软件 PWM 模式 ---------- */

/*
 * 软件 PWM 中断：按最近的脉冲边沿翻转 GPIO，并安排下一次中断。
 * AP 申请定时器时钟会等待 CP 邮箱应答，不能在中断里重复启动驱动。
 * 放在 ITCM 执行，避免与 WiFi 等模块争用 Flash 取指造成边沿抖动。
 */
static void servo_isr(timer_id_t id) __BK_SECTION(".itcm");

static void servo_isr(timer_id_t id)
{
    spin_lock(&s_lock);
    if (!s_started) {
        spin_unlock(&s_lock);
        return;
    }

    timer_ll_disable(s_timer, id);
    s_elapsed += s_delta;

    if (s_elapsed >= SERVO_CYCLE_US) {
        s_elapsed = 0;
        for (uint32_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
            s_left[i] = s_pulse[i];
            if (s_left[i] != 0) {
                gpio_ll_set_output_value(s_gpio, s_pin[i], 1);
            }
        }
    } else {
        for (uint32_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
            if (s_left[i] == 0) {
                continue;
            }
            if (s_left[i] <= s_delta) {
                s_left[i] = 0;
                gpio_ll_set_output_value(s_gpio, s_pin[i], 0);
            } else {
                s_left[i] -= s_delta;
            }
        }
    }

    uint32_t next = SERVO_CYCLE_US - s_elapsed;
    for (uint32_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
        if (s_left[i] != 0 && s_left[i] < next) {
            next = s_left[i];
        }
    }
    s_delta = next;

    // 关闭后按相对时间重装。该时序与 Servo_test2 一致，避免周期漂移。
    timer_ll_set_end_count(s_timer, id, next * (TIMER_CLOCK_FREQ_26M / 1000));
    timer_ll_enable(s_timer, id);
    spin_unlock(&s_lock);
}

static bk_err_t servo_engine_start(void)
{
    bk_err_t ret = bk_timer_driver_init();
    if (ret != BK_OK) {
        return ret;
    }
    // TIMER3 属于第二组定时器（INT_SRC_TIMER1），提到最高优先级避免被 WiFi 中断抢占
    ret = bk_int_set_priority(INT_SRC_TIMER1, 0);
    if (ret != BK_OK) {
        return ret;
    }
    if (bk_timer_get_enable_status() & (1U << SERVO_TIMER_ID)) {
        return BK_ERR_TIMER_IS_RUNNING;
    }

    s_elapsed = 0;
    s_delta = SERVO_CYCLE_US;
    ret = bk_timer_start(SERVO_TIMER_ID, SERVO_CYCLE_US / 1000, servo_isr);
    if (ret != BK_OK) {
        return ret;
    }

    // SDK 的启动函数可能只记录内部错误，核对使能位和 26MHz 时钟换算结果。
    if (!(bk_timer_get_enable_status() & (1U << SERVO_TIMER_ID)) ||
        bk_timer_get_period(SERVO_TIMER_ID) != SERVO_CYCLE_US / 1000 * TIMER_CLOCK_FREQ_26M) {
        bk_timer_stop(SERVO_TIMER_ID);
        bk_timer_cancel(SERVO_TIMER_ID);
        return BK_FAIL;
    }
    uint32_t flags = servo_lock();
    s_started = true;
    servo_unlock(flags);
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
    bk_err_t ret = gpio_dev_unmap(pin);
    if (ret != BK_OK) {
        return ret;
    }

    gpio_ll_set_output_value(s_gpio, pin, 0);
    ret = bk_gpio_set_config(pin, &cfg);
    if (ret != BK_OK) {
        return ret;
    }
    if (!gpio_ll_check_output_enable(s_gpio, pin) || gpio_ll_check_func_mode_enable(s_gpio, pin)) {
        bk_gpio_disable_output(pin);
        return BK_FAIL;
    }
    return BK_OK;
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

/*
 * 停止所有通道输出：引脚拉低、关闭定时器，但保留通道占用关系。
 * 下一次写角度会自动调用 servo_resume 重新输出。
 */
static bk_err_t servo_stop_all_internal(bool check_seq, uint32_t expected_seq)
{
    if (s_mode == SERVO_HW) {
        uint32_t flags = servo_lock();
        if (check_seq && s_write_seq != expected_seq) {
            servo_unlock(flags);
            return BK_OK;
        }
        for (uint8_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
            if (s_owner[i] != NULL) {
                bk_pwm_stop((pwm_chan_t)i);
            }
        }
        s_hw_paused = true;
        servo_unlock(flags);
        return BK_OK;
    }

    /*
     * 不在脉冲高电平期间强行拉低 GPIO。否则停止动作的瞬间会产生一个
     * 异常窄脉冲，舵机可能突然跳到错误角度。通常几毫秒内即可等到所有
     * 通道自然变低，25ms 上限只用于定时器异常时的保护。
     */
    for (uint8_t i = 0; i < 25; i++) {
        uint32_t flags = servo_lock();
        if (check_seq && s_write_seq != expected_seq) {
            servo_unlock(flags);
            return BK_OK;
        }
        bool started = s_started;
        bool high = servo_any_high_locked();

        if (!started || !high) {
            for (uint8_t j = 0; j < SERVO_MAX_CHANNELS; j++) {
                if (s_owner[j] != NULL) {
                    s_left[j] = 0;
                    gpio_ll_set_output_value(s_gpio, s_pin[j], 0);
                }
            }
            s_started = false;
            if (!started) {
                servo_unlock(flags);
                return BK_OK;
            }
            bk_err_t ret = bk_timer_stop(SERVO_TIMER_ID);
            if (ret == BK_OK)
                ret = bk_timer_cancel(SERVO_TIMER_ID);
            servo_unlock(flags);
            return ret;
        }
        servo_unlock(flags);
        rtos_delay_milliseconds(1);   // 等当前高电平脉冲结束 1ms
    }

    /* 定时器异常时仍需关闭输出，避免动作线程永久阻塞。 */
    uint32_t flags = servo_lock();
    if (check_seq && s_write_seq != expected_seq) {
        servo_unlock(flags);
        return BK_OK;
    }
    for (uint8_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
        if (s_owner[i] != NULL) {
            s_left[i] = 0;
            gpio_ll_set_output_value(s_gpio, s_pin[i], 0);
        }
    }
    bool was_started = s_started;
    s_started = false;
    if (!was_started) {
        servo_unlock(flags);
        return BK_OK;
    }
    bk_err_t ret = bk_timer_stop(SERVO_TIMER_ID);
    if (ret == BK_OK)
        ret = bk_timer_cancel(SERVO_TIMER_ID);
    servo_unlock(flags);
    return ret;
}

bk_err_t servo_stop_all(void)
{
    return servo_stop_all_internal(false, 0);
}

/*
 * 恢复所有通道输出。
 * 软件模式重新启动 TIMER3，下一个 20ms 周期重新输出已保存的脉宽。
 */
bk_err_t servo_resume(void)
{
    servo_write_seq_advance();
    if (s_mode == SERVO_HW) {
        for (uint8_t i = 0; i < SERVO_MAX_CHANNELS; i++) {
            if (s_owner[i] != NULL) {
                bk_pwm_start((pwm_chan_t)i);
            }
        }
        s_hw_paused = false;
        return BK_OK;
    }

    if (!servo_any_active() || s_started) {
        return BK_OK;
    }
    return servo_engine_start();
}

/*
 * 等待舵机到位后关闭 PWM。
 * 等待期间如果有新的角度写入或恢复输出，则放弃本次关闭，交给新指令处理。
 * hold_ms 单位 ms，建议 1500ms 覆盖 180 度行程。
 */
void servo_hold_then_stop(uint32_t hold_ms)
{
    uint32_t seq = servo_write_seq_get();

    while (hold_ms > 0) {
        uint32_t step = (hold_ms > 20) ? 20 : hold_ms;
        rtos_delay_milliseconds(step);
        hold_ms -= step;
        if (servo_write_seq_get() != seq) {
            return;
        }
    }
    servo_stop_all_internal(true, seq);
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
        return servo_write_microseconds(servo, servo->pulse_us);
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
        ret = bk_gpio_driver_init();
        if (ret == BK_OK) {
            ret = servo_pin_init(pin);
        }
        if (ret != BK_OK) {
            return ret;
        }
        if (!s_started) {
            ret = servo_engine_start();
            if (ret != BK_OK) {
                bk_gpio_disable_output(pin);
                return ret;
            }
        }

        uint32_t flags = servo_lock();
        s_pin[channel] = pin;
        s_pulse[channel] = servo->pulse_us;
        servo_unlock(flags);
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
        // AP 双核下与中断互斥，避免解绑后再次拉高或访问无效引脚。
        uint32_t flags = servo_lock();
        s_pulse[channel] = 0;
        s_left[channel] = 0;
        gpio_ll_set_output_value(s_gpio, s_pin[channel], 0);
        s_pin[channel] = GPIO_NUM;
        servo_unlock(flags);
    }

    s_owner[channel] = NULL;
    servo->active = false;
    servo->channel = UINT8_MAX;
    servo->pin = GPIO_NUM;

    if (s_mode == SERVO_SW && !servo_any_active()) {
        if (!s_started) {
            return BK_OK;
        }
        uint32_t flags = servo_lock();
        bk_err_t ret = bk_timer_stop(SERVO_TIMER_ID);
        if (ret == BK_OK) {
            s_started = false;
            ret = bk_timer_cancel(SERVO_TIMER_ID);
        }
        servo_unlock(flags);
        return ret;
    }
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
    bool paused = (s_mode == SERVO_SW) ? !s_started : s_hw_paused;

    // 目标脉宽未变化且输出未暂停时不重复更新，减少动作重复调用时的中断临界区操作
    if (servo->active && servo->pulse_us == (uint32_t)pulse_us && !paused) {
        return BK_OK;
    }
    servo->pulse_us = (uint32_t)pulse_us;
    servo_write_seq_advance();

    if (!servo->active) {
        return BK_OK;
    }

    if (s_mode == SERVO_HW) {
        bk_err_t ret = servo_hw_write(servo);
        if (ret == BK_OK && s_hw_paused) {
            ret = servo_resume();
        }
        return ret;
    }

    uint32_t flags = servo_lock();
    s_pulse[servo->channel] = servo->pulse_us;
    servo_unlock(flags);
    if (!s_started) {
        return servo_resume();
    }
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
