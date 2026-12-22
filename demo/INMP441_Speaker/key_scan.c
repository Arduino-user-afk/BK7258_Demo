/*
 * 三按键非阻塞扫描模块
 *
 * 硬件：
 *   P17 -> GPIO17，上一首
 *   P16 -> GPIO16，下一首
 *   P14 -> GPIO14，暂停/继续
 * 三个按键均内部上拉，按下时引脚对地导通，读到低电平。
 *
 * 消抖思路：
 *   每次扫描记录原始电平 raw 和变化时间 raw_time；
 *   raw 连续保持 debounce_ms 不变才更新稳定电平 stable；
 *   只在 stable 从松开(1)变为按下(0)时产生一次事件，避免长按重复触发。
 */

#include "key_scan.h"

#include <driver/gpio.h>
#include <os/os.h>
#include <components/log.h>

#include "gpio_driver.h"

#define TAG "KEY"


typedef struct {
    gpio_id_t pin;      // 按键引脚
    uint8_t event;      // 按下时产生的事件位
    uint8_t raw;        // 最近一次原始电平，1=松开，0=按下
    uint8_t stable;     // 消抖确认后的稳定电平
    uint32_t raw_time;  // raw 最近一次变化的时间戳，单位 ms
} key_item_t;

// 按键表：顺序与主循环无关，这里按 P17、P16、P14 排列便于对照原理图
static key_item_t s_keys[3] = {
    { GPIO_17, KEY_EVENT_PREV, 1, 1, 0 },
    { GPIO_16, KEY_EVENT_NEXT, 1, 1, 0 },
    { GPIO_14, KEY_EVENT_PLAY, 1, 1, 0 },
};

/* ---------- GPIO 初始化 ---------- */

/*
 * 配置单个按键引脚为上拉输入。
 * pin：GPIO 引脚号。
 * 返回 BK_OK 成功，失败返回 gpio_dev_unmap / bk_gpio_set_config 的错误码。
 * 副作用：取消该引脚的第二功能复用（P14/P16/P17 上电默认是 LCD 信号）。
 */
static bk_err_t key_configure(gpio_id_t pin)
{
    const gpio_config_t cfg = {
        .io_mode = GPIO_INPUT_ENABLE,
        .pull_mode = GPIO_PULL_UP_EN,       // 内部上拉，按键松开时稳定高电平
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };

    // P14/P16/P17 默认复用为 LCD 时钟/行/场同步，必须先取消复用再当普通输入用
    bk_err_t ret = gpio_dev_unmap(pin);
    if (ret != BK_OK)
        return ret;

    return bk_gpio_set_config(pin, &cfg);
}

bk_err_t key_scan_init(void)
{
    bk_err_t ret = bk_gpio_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "gpio driver init failed, ret=%d\n", ret);
        return ret;
    }

    for (int i = 0; i < 3; i++) {
        ret = key_configure(s_keys[i].pin);
        if (ret != BK_OK) {
            // 引脚只配置成上拉输入，不会主动驱动外部电路；
            // 失败时直接返回让上层决定是否继续，避免留下错误状态继续扫描
            BK_LOGE(TAG, "key gpio %d init failed, ret=%d\n", s_keys[i].pin, ret);
            return ret;
        }
    }

    // 记录上电初始电平，避免开机时按键恰好处于按下状态被误判成一次按键事件
    uint32_t now = rtos_get_time();
    for (int i = 0; i < 3; i++) {
        s_keys[i].raw = bk_gpio_get_input(s_keys[i].pin) ? 1 : 0;
        s_keys[i].stable = s_keys[i].raw;
        s_keys[i].raw_time = now;
    }

    return BK_OK;
}

/* ---------- 按键扫描 ---------- */

uint8_t key_scan(void)
{
    uint32_t now = rtos_get_time();
    uint8_t events = 0;

    for (int i = 0; i < 3; i++) {
        key_item_t *key = &s_keys[i];
        uint8_t raw = bk_gpio_get_input(key->pin) ? 1 : 0;

        if (raw != key->raw) {
            // 电平刚变化，只记录时间和新电平，等稳定 debounce_ms 后再确认
            key->raw = raw;
            key->raw_time = now;
            continue;
        }

        // 电平保持 20ms 不变，才把 raw 确认为稳定电平
        if (key->stable != key->raw && (uint32_t)(now - key->raw_time) >= 20) {
            key->stable = key->raw;
            // 只在稳定按下沿（低电平）产生事件；松开沿和长按都不重复触发
            if (key->stable == 0)
                events |= key->event;
        }
    }

    return events;
}
