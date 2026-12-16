#ifndef __MAX98357_H__
#define __MAX98357_H__

#include <components/bk_audio_player/bk_audio_player_types.h>

/*
 * MAX98357 I2S 功放输出 sink
 *
 * 接线（MAX98357 U10 -> BK7258）：
 *   U10.2 BCLK -> P6/GPIO6（I2S1_CLK，I2S_GPIO_GROUP_0）
 *   U10.1 LRC  -> P7/GPIO7（I2S1_SYNC，左右声道时钟）
 *   U10.3 DIN  -> P9/GPIO9（I2S1_DOUT，PCM 数据）
 *   U10.7 VIN  -> 3V3，U10.6 GND -> GND
 *   U10.8/9 SPK+/SPK- -> 扬声器差分输出
 *   U10.4 GAIN 悬空 -> 默认增益；U10.5 SD 悬空 -> 默认使能/声道
 *
 * 说明：
 *   - 复用 Armino SDK 的 raw_stream + i2s_stream 组成输出 pipeline，
 *     不重写 I2S 驱动。
 *   - BK7258 作为 I2S 主机，给 MAX98357 提供 BCLK/LRC。
 *   - 本 sink 提供 16bit PCM 软件音量和静音；暂停时关闭 pipeline，
 *     继续时重建 pipeline，避免 DMA 缓冲反复输出旧数据。
 */

/*
 * 获取 MAX98357 sink 的操作表。
 * 返回常量 ops 指针，注册给 bk_audio_player_register_sink() 使用，无需释放。
 */
const bk_audio_player_sink_ops_t *max98357_get_sink_ops(void);

#endif
