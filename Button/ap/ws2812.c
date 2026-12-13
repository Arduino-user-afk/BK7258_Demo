#include "ws2812.h"

#include <driver/pwm.h>
#include <os/os.h>
#include <bk_misc.h>

#include "armstar.h"
#include "pwm_ll.h"

/*
 * 驱动使用 PWM0 的比较事件逐位发送 WS2812 数据。BK7258 SDK 默认将
 * PWM0 映射到 P18；每个 PWM 周期对应一个数据位，周期约为 1.27 us。
 */
#define WS2812_PWM_CHANNEL          PWM_CH_0 /* PWM 驱动接口使用的逻辑通道编号。 */
#define WS2812_PWM_ID               PWM_ID_0 /* 底层寄存器接口使用的 PWM 硬件单元编号。 */
#define WS2812_FRAME_BYTES          (WS2812_LED_COUNT * 3) /* 每颗灯由 GRB 三个字节组成。 */
#define WS2812_PWM_PERIOD           33 /* PWM 周期计数；26 MHz 时钟下约为 1.27 us。 */
#define WS2812_T0H_TICKS            9 /* 数据 0 的高电平计数，约为 0.35 us。 */
#define WS2812_T1H_TICKS            18 /* 数据 1 的高电平计数，约为 0.69 us。 */
#define WS2812_RESET_US             300 /* 帧结束后的低电平复位/锁存时间，单位 us。 */
#define WS2812_STARTUP_CLEAR_FRAMES 3 /* 启动时连续发送的全灭帧数，用于清除旧状态。 */
#define WS2812_POLL_LIMIT           8192 /* 等待计数器变化的最大轮询次数，防止永久等待。 */

typedef struct {
    /* 应用层按常用 RGB 顺序保存，发送时再转换为灯珠要求的 GRB 顺序。 */
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} ws2812_color_t;

static ws2812_color_t s_led_colors[WS2812_LED_COUNT];
static bool s_pwm_ready;
/* 应用可在启动时或运行中调用亮度设置接口修改；默认值为不缩放。 */
static uint8_t s_brightness_max = UINT8_MAX;

/*
 * 初始化 PWM 驱动和 PWM0 通道，设置初始低电平及比较输出模式后启动通道。
 * 该函数只负责建立稳定的 P18 PWM 输出；WS2812B_Init() 随后会执行启动清屏。
 */
static bk_err_t ws2812_pwm_init(void)
{
    pwm_init_config_t config = PWM_DEFAULT_PWM_CONFIG();
    bk_err_t ret = bk_pwm_driver_init();
    if (ret != BK_OK) {
        return ret;
    }

    config.period_cycle = WS2812_PWM_PERIOD;
    config.duty_cycle = WS2812_PWM_PERIOD - WS2812_T0H_TICKS;
    config.duty2_cycle = 0;
    config.duty3_cycle = 0;

    ret = bk_pwm_init(WS2812_PWM_CHANNEL, &config);
    if (ret != BK_OK) {
        return ret;
    }

    ret = bk_pwm_set_init_signal_low(WS2812_PWM_CHANNEL);
    if (ret != BK_OK) {
        return ret;
    }

    /* 开启比较值预装载，并先设置为强制低电平，避免初始化阶段误输出数据。 */
    pwm_ll_set_pwm_cr1_oc1pe(WS2812_PWM_ID, 1);
    pwm_ll_set_pwm_ccmr_oc1m(WS2812_PWM_ID, 4);

    ret = bk_pwm_start(WS2812_PWM_CHANNEL);
    if (ret == BK_OK) {
        s_pwm_ready = true;
    }
    return ret;
}

/*
 * 等待 PWM 计数器从周期末回到周期起点，用来对齐下一个 WS2812 数据位。
 * 若轮询次数耗尽仍未检测到计数回绕，返回超时，避免发送任务永久卡住。
 */
static bk_err_t ws2812_wait_pwm_period(void)
{
    uint32_t previous = pwm_ll_get_tim1_cnt_value(WS2812_PWM_ID);

    for (uint32_t i = 0; i < WS2812_POLL_LIMIT; i++) {
        uint32_t current = pwm_ll_get_tim1_cnt_value(WS2812_PWM_ID);
        if (current < previous) {
            return BK_OK;
        }
        previous = current;
    }

    return BK_ERR_TIMEOUT;
}

/*
 * 等待计数器到达最后一位的比较点，确保最后一个高电平脉冲已经结束，
 * 再把 PWM 输出切换为低电平，避免截断最后一位数据。
 */
static bk_err_t ws2812_wait_pwm_compare(uint32_t compare)
{
    for (uint32_t i = 0; i < WS2812_POLL_LIMIT; i++) {
        if (pwm_ll_get_tim1_cnt_value(WS2812_PWM_ID) >= compare) {
            return BK_OK;
        }
    }

    return BK_ERR_TIMEOUT;
}

/*
 * 将应用层 0~255 的颜色分量缩放到当前设定的最大输出值。
 * 例如上限为 32 时，输入 255 实际发送 32；上限为 255 时不降低亮度。
 */
static uint8_t ws2812_scale_brightness(uint8_t value)
{
    return (uint16_t)value * s_brightness_max / UINT8_MAX;
}

/*
 * 将 12 颗灯珠的 RGB 缓存转换为 WS2812B 所需的逐灯 GRB 字节帧，
 * 并对每个颜色分量应用亮度缩放。帧大小为 12 × 3 字节。
 */
static void ws2812_build_frame(uint8_t frame[WS2812_FRAME_BYTES])
{
    for (uint32_t led = 0; led < WS2812_LED_COUNT; led++) {
        uint32_t offset = led * 3;
        frame[offset] = ws2812_scale_brightness(s_led_colors[led].green);
        frame[offset + 1] = ws2812_scale_brightness(s_led_colors[led].red);
        frame[offset + 2] = ws2812_scale_brightness(s_led_colors[led].blue);
    }
}

/*
 * 读取帧中按高位优先排列的一个数据位，并返回对应的 PWM 高电平宽度：
 * 数据 0 使用 T0H，数据 1 使用 T1H。
 */
static uint32_t ws2812_bit_high_ticks(const uint8_t *frame, uint32_t bit)
{
    uint32_t value = (frame[bit / 8] >> (7 - (bit % 8))) & 1;
    return value ? WS2812_T1H_TICKS : WS2812_T0H_TICKS;
}

/*
 * 发送完整的 12 灯颜色帧。发送期间暂时关闭中断，减少软件更新 PWM 比较值
 * 时被其他中断打断造成的位间隔抖动；每位结束后切换到下一位的比较值。
 * 完成后输出低电平至少 300 us，作为 WS2812B 的复位/锁存间隔。
 * PWM 未就绪时返回状态错误，等待计数器超时则返回超时错误。
 */
static bk_err_t ws2812_send_frame(void)
{
    uint8_t frame[WS2812_FRAME_BYTES];
    const uint32_t total_bits = WS2812_FRAME_BYTES * 8;
    bk_err_t ret = BK_OK;
    GLOBAL_INT_DECLARATION();

    if (!s_pwm_ready) {
        return BK_ERR_STATE;
    }

    ws2812_build_frame(frame);
    GLOBAL_INT_DISABLE();

    pwm_ll_set_ccr1_value(WS2812_PWM_ID, ws2812_bit_high_ticks(frame, 0));
    ret = ws2812_wait_pwm_period();
    if (ret == BK_OK) {
        pwm_ll_set_pwm_ccmr_oc1m(WS2812_PWM_ID, 3);
    }

    for (uint32_t bit = 0; ret == BK_OK && bit < total_bits; bit++) {
        ret = ws2812_wait_pwm_period();
        if (ret != BK_OK) {
            break;
        }

        if (bit + 1 < total_bits) {
            pwm_ll_set_ccr1_value(WS2812_PWM_ID,
                                  ws2812_bit_high_ticks(frame, bit + 1));
        }
    }

    if (ret == BK_OK) {
        ret = ws2812_wait_pwm_compare(
            ws2812_bit_high_ticks(frame, total_bits - 1));
    }

    pwm_ll_set_pwm_ccmr_oc1m(WS2812_PWM_ID, 4);
    GLOBAL_INT_RESTORE();
    bk_delay_us(WS2812_RESET_US);

    return ret;
}

/*
 * 上电清屏前先维持复位低电平，再发送多帧全零颜色数据。
 * 多帧清零用于覆盖灯珠上电、复位或先前通信异常后可能保留的旧颜色。
 */
static bk_err_t ws2812_clear_startup(void)
{
    bk_delay_us(WS2812_RESET_US);

    for (uint32_t i = 0; i < WS2812_STARTUP_CLEAR_FRAMES; i++) {
        bk_err_t ret = ws2812_send_frame();
        if (ret != BK_OK) {
            return ret;
        }
    }

    return BK_OK;
}

/*
 * 对外初始化入口：清空软件颜色缓存，初始化 P18/PWM0，并完成启动清屏。
 * 必须先调用本函数成功，之后才能调用其他设置或更新接口。
 */
bk_err_t WS2812B_Init(void)
{
    for (uint32_t led = 0; led < WS2812_LED_COUNT; led++) {
        s_led_colors[led] = (ws2812_color_t){0};
    }

    bk_err_t ret = ws2812_pwm_init();
    if (ret != BK_OK) {
        return ret;
    }

    return ws2812_clear_startup();
}

/*
 * 设置颜色分量缩放后的最大输出值，范围为 0~255。
 * 该函数只更改软件亮度设置，不刷新当前画面；下次发送数据时生效。
 */
bk_err_t WS2812B_SetBrightness(uint8_t brightness)
{
    s_brightness_max = brightness;
    return BK_OK;
}

/*
 * 设置指定灯珠的 RGB 缓存值，但不立即发送数据。
 * led_num 从 0 开始，范围为 0~11；越界时返回参数错误。
 */
bk_err_t Set_LED_Color(uint8_t led_num, uint8_t red, uint8_t green, uint8_t blue)
{
    if (led_num >= WS2812_LED_COUNT) {
        return BK_ERR_PARAM;
    }

    s_led_colors[led_num] = (ws2812_color_t) {
        .red = red,
        .green = green,
        .blue = blue,
    };
    return BK_OK;
}

/*
 * 将当前 12 颗灯珠的颜色缓存转换成 GRB 帧并发送、锁存到灯带。
 * 多次调用 Set_LED_Color() 后调用一次本函数，可同时更新整条灯带。
 */
bk_err_t WS2812_Update(void)
{
    return ws2812_send_frame();
}

/*
 * 将所有灯珠的缓存设为同一个 RGB 颜色，并立即发送更新。
 * RGB 参数范围为 0~255，实际输出会受 WS2812B_SetBrightness() 设置的亮度上限限制。
 */
bk_err_t Color_LED(uint8_t red, uint8_t green, uint8_t blue)
{
    for (uint8_t led = 0; led < WS2812_LED_COUNT; led++) {
        s_led_colors[led] = (ws2812_color_t) {
            .red = red,
            .green = green,
            .blue = blue,
        };
    }

    return WS2812_Update();
}

/*
 * 单色累积流水效果：先清空灯带，再从第 0 颗开始逐颗设置为指定颜色；
 * 每增加一颗就发送整帧，因此之前点亮的灯会保持亮起。完成后全灭。
 * delay_ms 是每颗灯点亮后及最后熄灭后的等待时间，单位毫秒；想调整调用
 * 此 API 的效果速度，应改调用处传入的 delay_ms。总时长约为
 * (WS2812_LED_COUNT + 1) * delay_ms，另加少量发送帧的时间。
 */
bk_err_t Color_Wipe(uint8_t red, uint8_t green, uint8_t blue, uint32_t delay_ms)
{
    bk_err_t ret = Color_LED(0, 0, 0);
    if (ret != BK_OK) {
        return ret;
    }

    for (uint8_t led = 0; led < WS2812_LED_COUNT; led++) {
        ret = Set_LED_Color(led, red, green, blue);
        if (ret != BK_OK) {
            return ret;
        }

        ret = WS2812_Update();
        if (ret != BK_OK) {
            return ret;
        }
        rtos_delay_milliseconds(delay_ms);
    }

    ret = Color_LED(0, 0, 0);
    if (ret == BK_OK) {
        rtos_delay_milliseconds(delay_ms);
    }
    return ret;
}

/*
 * 预设多色累积流水效果：每颗灯使用下方颜色表中对应的 RGB 颜色，
 * 依次点亮并保留已点亮的灯，最后清空灯带。delay_ms 控制每步及结束熄灭
 * 后的停留时间，单位毫秒；开始清屏后还会等待 delay_ms / 2。想调整调用
 * 此 API 的效果速度，应改调用处传入的 delay_ms。总时长约为
 * (WS2812_LED_COUNT + 1.5) * delay_ms，另加少量发送帧的时间。
 */
bk_err_t Color_Wipe_DIY(uint32_t delay_ms)
{
    static const ws2812_color_t colors[WS2812_LED_COUNT] = {
        {255, 0, 0},     /* 红色 */
        {255, 96, 0},    /* 橙色 */
        {255, 255, 0},   /* 黄色 */
        {0, 255, 0},     /* 绿色 */
        {0, 255, 255},   /* 青色 */
        {0, 0, 255},     /* 蓝色 */
        {64, 0, 128},    /* 靛蓝色 */
        {192, 0, 255},   /* 紫色 */
        {255, 255, 255}, /* 白色 */
        {255, 64, 96},   /* 粉色 */
        {96, 255, 0},    /* 黄绿色 */
        {0, 128, 128},   /* 蓝绿色 */
    };

    bk_err_t ret = Color_LED(0, 0, 0);
    if (ret != BK_OK) {
        return ret;
    }
    rtos_delay_milliseconds(delay_ms / 2);

    for (uint8_t led = 0; led < WS2812_LED_COUNT; led++) {
        ret = Set_LED_Color(led, colors[led].red, colors[led].green,
                            colors[led].blue);
        if (ret != BK_OK) {
            return ret;
        }

        ret = WS2812_Update();
        if (ret != BK_OK) {
            return ret;
        }
        rtos_delay_milliseconds(delay_ms);
    }

    ret = Color_LED(0, 0, 0);
    if (ret == BK_OK) {
        rtos_delay_milliseconds(delay_ms);
    }
    return ret;
}

/*
 * 所有灯珠同步从起始 RGB 颜色渐变到目标 RGB 颜色。
 * 每次将各通道分别向目标值靠近 1，并发送整帧；delay_ms 是每一步之后的
 * 等待时间，单位毫秒。想调整渐变速度，应改调用处传入的 delay_ms；
 * 总时长约为三个颜色通道差值绝对值最大值 * delay_ms。
 * 即使某个通道已经到达目标值，其他通道仍继续变化。函数阻塞到渐变完成，
 * 完成时所有灯珠保持目标颜色；若起点和终点相同，则直接设置目标颜色。
 */
bk_err_t Simple_Fade(uint8_t r1, uint8_t g1, uint8_t b1,
                     uint8_t r2, uint8_t g2, uint8_t b2,
                     uint16_t delay_ms)
{
    uint8_t red = r1;
    uint8_t green = g1;
    uint8_t blue = b1;
    bk_err_t ret;

    if (red == r2 && green == g2 && blue == b2) {
        return Color_LED(r2, g2, b2);
    }

    while (red != r2 || green != g2 || blue != b2) {
        if (red < r2) {
            red++;
        } else if (red > r2) {
            red--;
        }

        if (green < g2) {
            green++;
        } else if (green > g2) {
            green--;
        }

        if (blue < b2) {
            blue++;
        } else if (blue > b2) {
            blue--;
        }

        ret = Color_LED(red, green, blue);
        if (ret != BK_OK) {
            return ret;
        }
        rtos_delay_milliseconds(delay_ms);
    }

    return BK_OK;
}
