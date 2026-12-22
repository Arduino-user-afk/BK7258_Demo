#ifndef __BLUETOOTH_PLAYER_CONFIG_H__
#define __BLUETOOTH_PLAYER_CONFIG_H__

/*
 * 蓝牙音箱工程配置
 *
 * 数据通路：
 *   手机 A2DP 音频 -> BK7258 蓝牙 Host(SBC 解码) -> I2S group0 TX(P6/P7/P9)
 *     -> ES8311 DAC -> NS4150B -> 喇叭
 */

// 蓝牙设备名称前缀，实际广播名为 "前缀_XXXXXX"（MAC 后 3 字节）
#define BLUETOOTH_PLAYER_NAME              "BK7258_SPK"

// 每个 SBC 帧缓存节点大小上限相关的帧数：15 个 block * 5 组 = 75 帧
#define A2DP_SBC_MAX_FRAME_NUMS            (15 * 5)

// A2DP 消息队列深度，用于缓存蓝牙回调送来的编码帧
#define BT_AUDIO_SINK_DEMO_MSG_COUNT       60

// A2DP 管理任务优先级与栈大小
#define A2DP_SINK_DEMO_TASK_PRIORITY       4
#define A2DP_SINK_DEMO_TASK_STACK_SIZE     4096
#define A2DP_SPEAKER_THREAD_PRI           (BEKEN_DEFAULT_WORKER_PRIORITY - 2)
#define A2DP_SPEAKER_THREAD_STACK_SIZE     4096

// 默认 AVRCP 音量 0~127，默认取最大值的约 10%，手机连接后可调
#define DEFAULT_A2DP_VOLUME                13

// 页面扫描参数：interval 1.28s，window 11.25ms
#define PAGE_SCAN_INTV                     0x0800
#define PAGE_SCAN_WIN                      0x00B4

// 连接超时 16s（单位 0.625ms）与重连间隔 2s
#define CONFIG_PAGE_TIMEOUT                16000
#define CONFIG_RECONN_INTERVAL             2000

#endif /* __BLUETOOTH_PLAYER_CONFIG_H__ */
