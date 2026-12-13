#ifndef WS2812_H
#define WS2812_H

#include <common/bk_err.h>

#define WS2812_LED_COUNT 12 /* 当前灯带的灯珠数量；编号范围为 0~11。 */

/*
 * 初始化 P18/PWM0 的 PWM 输出，并清空 12 颗灯珠的颜色缓存。
 * 随后保持数据线低电平并发送 3 帧全灭数据，清除灯珠可能锁存的旧状态。
 * 必须先调用且确认返回 BK_OK，再使用其他 WS2812 接口。
 */
bk_err_t WS2812B_Init(void);

/*
 * 设置整条灯带的亮度上限，范围为 0~255。
 * 255 表示不缩放，32 表示最大颜色分量输出为 32。可在 WS2812B_Init() 前
 * 设置初始亮度，初始化不会覆盖此设置；设置后不立即刷新，后续发送时生效。
 */
bk_err_t WS2812B_SetBrightness(uint8_t brightness);

/*
 * 设置单颗灯珠的 RGB 颜色缓存，不会立即发送。
 * led_num 为从 0 开始的灯珠编号，有效范围 0~11；red/green/blue 为 0~255。
 * 颜色数据会在发送时转换成 WS2812B 的 GRB 顺序，并按驱动亮度上限缩放。
 * 设置多颗灯后调用 WS2812_Update()，即可一次性发送并显示全部缓存颜色。
 * 编号越界时返回 BK_ERR_PARAM。此函数只写入软件缓存，不执行 PWM 发送；
 * 请先调用 WS2812B_Init()，否则后续初始化会重新清空这些缓存数据。
 */
bk_err_t Set_LED_Color(uint8_t led_num, uint8_t red, uint8_t green, uint8_t blue);

/*
 * 将当前 12 颗灯珠的 RGB 缓存转换为 GRB 数据帧，经 P18/PWM0 发送，
 * 并在帧后保持低电平复位间隔，使灯珠锁存新颜色。
 * 调用前需先成功执行 WS2812B_Init()；返回 BK_OK 表示发送完成。
 */
bk_err_t WS2812_Update(void);

/*
 * 将全部 12 颗灯设置成相同 RGB 颜色并立即发送更新。
 * 三个颜色参数范围均为 0~255；驱动会按固定亮度上限缩放后再发送。
 * 例如 Color_LED(255, 0, 0) 表示全灯红色，Color_LED(0, 0, 0) 表示全灭。
 */
bk_err_t Color_LED(uint8_t red, uint8_t green, uint8_t blue);

/*
 * 单色累积流水：先熄灭灯带，再从第 0 颗起逐颗点亮指定颜色，
 * 每点亮一颗就更新整帧，之前点亮的灯保持亮起；全部完成后熄灭灯带。
 * red/green/blue 为颜色分量，delay_ms 为每颗灯亮起后的等待毫秒数；
 * 改调用处的 delay_ms 可调速。12 颗灯时总时长约为 13 * delay_ms。
 * 函数在调用任务中阻塞执行整个效果，PWM 或帧发送错误通过返回值报告。
 */
bk_err_t Color_Wipe(uint8_t red, uint8_t green, uint8_t blue, uint32_t delay_ms);

/*
 * 预设多色累积流水：按 ws2812.c 内置的 12 色表为对应灯珠逐颗设色，
 * 每步发送更新，所有灯点亮后再全灭。delay_ms 控制每颗灯及最后熄灭后的
 * 停留时间；开始清屏后会额外等待约 delay_ms/2。12 颗灯时总时长约为
 * 13.5 * delay_ms。函数阻塞至效果播放完成。
 */
bk_err_t Color_Wipe_DIY(uint32_t delay_ms);

/*
 * 令全部灯珠同步从起始颜色渐变到目标颜色。
 * r1/g1/b1 为起始 RGB，r2/g2/b2 为目标 RGB，分量范围均为 0~255；
 * 每一步将仍未到达目标的通道加 1 或减 1，再更新整条灯带。
 * delay_ms 为每一步颜色变化后的等待毫秒数，调大此参数会减慢渐变；
 * 总步数约为三个颜色通道差值绝对值中的最大值。渐变完成后保持目标颜色。
 * 函数会阻塞调用任务；颜色输入会按驱动的固定亮度上限缩放。
 */
bk_err_t Simple_Fade(uint8_t r1, uint8_t g1, uint8_t b1,
                     uint8_t r2, uint8_t g2, uint8_t b2,
                     uint16_t delay_ms);

#endif