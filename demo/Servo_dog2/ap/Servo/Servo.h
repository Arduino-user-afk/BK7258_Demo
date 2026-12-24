/*
 * 舵机驱动接口，支持 GPIO 软件 PWM 和片上硬件 PWM。
 * 默认引脚见 usr_gpio_cfg.h 的 SERVO_PWMx_PIN。
 * 软件模式使用硬件定时器按边沿调度，周期 20ms（50Hz）。
 * 默认脉宽 500~2500us 对应 0~180 度。
 */
#ifndef SERVO_H
#define SERVO_H

#include <stdbool.h>
#include <stdint.h>
#include <driver/gpio_types.h>
#include <common/bk_err.h>

#ifdef __cplusplus
extern "C" {
#endif

// 控制脉宽范围，单位 us；换型号舵机时改这里或调用 servo_attach_range
#define SERVO_MIN_PULSE_US     500
#define SERVO_MAX_PULSE_US     2500
#define SERVO_DEFAULT_PULSE_US 1500
// 软件通道数，也是可同时驱动的舵机上限（受引脚映射表长度限制）
#define SERVO_MAX_CHANNELS     12

// 一个舵机实例独占一路 PWM 通道
typedef struct {
    gpio_id_t pin;          // 占用的引脚，未连接时为 GPIO_NUM
    uint32_t pulse_us;      // 当前脉宽，单位 us
    uint16_t min_us;        // 0 度对应脉宽，单位 us
    uint16_t max_us;        // 180 度对应脉宽，单位 us
    uint8_t channel;        // 占用的 PWM 通道号，未连接时为 UINT8_MAX
    bool initialized;       // servo_init 是否已调用
    bool active;            // PWM 是否正在输出
} servo_t;

// 输出模式：软件定时器或片上 PWM
typedef enum {
    SERVO_SW = 0,   // GPIO + 定时器软件 PWM，各通道完全独立（默认）
    SERVO_HW = 1,   // 片上 PWM，脉冲稳定且占用 CPU 最少
} servo_mode_t;

/*
 * 复位实例字段，不访问硬件。
 * 必须先于其它接口调用，否则其余接口返回 BK_ERR_NOT_INIT。
 */
void servo_init(servo_t *servo);

/*
 * 选择输出模式，必须在 attach 之前调用。
 * 已有通道处于连接状态时返回 BK_ERR_BUSY，需先全部 detach。
 */
bk_err_t servo_set_mode(servo_mode_t mode);

/* 查询当前输出模式 */
servo_mode_t servo_get_mode(void);

/*
 * 按默认脉宽范围（500~2500us）连接引脚，内部转调 servo_attach_range。
 * 返回值：BK_ERR_NOT_SUPPORT 表示引脚不在默认 PWM 映射中，
 *         BK_ERR_BUSY 表示该通道已被另一个实例占用。
 */
bk_err_t servo_attach(servo_t *servo, gpio_id_t pin);

/*
 * 按自定义脉宽范围连接引脚，启动 50Hz PWM。
 *
 * pin    : 默认映射中的 PWM 引脚
 * min_us : 0 度脉宽，须大于 0 且小于 max_us
 * max_us : 180 度脉宽，须小于 20000（不能超过一个 PWM 周期）
 * 副作用 : 初始化 PWM 驱动并使能输出；失败时回滚字段，不留下半初始化状态。
 */
bk_err_t servo_attach_range(servo_t *servo, gpio_id_t pin, uint16_t min_us, uint16_t max_us);

/*
 * 停止 PWM 并释放通道，引脚恢复未连接状态。
 * 未连接时直接返回 BK_OK，重复调用安全。
 */
bk_err_t servo_detach(servo_t *servo);

/*
 * 按角度设置脉宽。
 * value 小于 500 时按角度处理（0~180，越界钳位），
 * 大于等于 500 时按微秒脉宽处理，便于直接传 1500 这种值。
 */
bk_err_t servo_write(servo_t *servo, int value);

/*
 * 直接设置脉宽，单位 us；超出实例 min_us~max_us 时钳位。
 * 未连接时只记录数值，连接后才真正输出。
 */
bk_err_t servo_write_microseconds(servo_t *servo, int pulse_us);

//读取当前角度（0~180）；实例无效或范围非法时返回 
int servo_read(const servo_t *servo);

//读取当前脉宽，单位 us；实例无效时返回 0 
int servo_read_microseconds(const servo_t *servo);

/* 查询 PWM 是否正在输出 */
bool servo_attached(const servo_t *servo);

/*
 * 等当前脉冲自然结束后停止所有通道的 PWM 并拉低引脚，保留通道占用关系。
 * 避免停止瞬间截断脉冲造成舵机跳动；下一次写角度会自动恢复输出。
 */
bk_err_t servo_stop_all(void);

/* 恢复被 servo_stop_all 暂停的 PWM 输出，重复调用安全 */
bk_err_t servo_resume(void);

/*
 * 等待 hold_ms（单位 ms）让舵机到位后关闭 PWM。
 * 等待期间若有新的角度写入或恢复输出，则放弃关闭，避免误关新动作。
 */
void servo_hold_then_stop(uint32_t hold_ms);

#ifdef __cplusplus
}
#endif

#endif
