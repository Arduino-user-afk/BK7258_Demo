#ifndef __A2DP_SINK_H__
#define __A2DP_SINK_H__

#include <stdint.h>

/*
 * 初始化 A2DP Sink（蓝牙音箱接收端）。
 * 内部完成 A2DP/AVRCP 回调注册、SBC 解码任务和手机音频输出到 ES8311+NS4150B。
 * 返回 0 成功，负数失败。
 */
int a2dp_sink_init(void);

/*
 * 获取当前蓝牙音乐音量，范围 0~127。
 */
uint8_t a2dp_sink_get_volume(void);

/*
 * 设置蓝牙音乐音量，范围 0~127（0 静音，127 最大）。
 * 副作用：同步更新 ES8311+NS4150B 数字音量，并在当前有连接手机时保存到配对信息。
 */
void a2dp_sink_set_volume(uint8_t volume);

#endif /* __A2DP_SINK_H__ */
