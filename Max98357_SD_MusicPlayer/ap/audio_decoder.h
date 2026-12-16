#ifndef __AUDIO_DECODER_H__
#define __AUDIO_DECODER_H__

#include <common/bk_include.h>

/*
 * 音乐播放封装模块
 *
 * 基于 Armino bk_audio_player 实现：
 *   - 文件读取：复用 SDK 的 file source（FatFs + VFS）
 *   - 解码：复用 SDK 各格式 decoder 插件，不重写解码器
 *   - 输出：注册本工程的 max98357 sink（I2S）
 *
 * 播放流程：
 *   上电扫描 /sd0 根目录 -> 按文件名排序 -> 加入播放列表 -> 默认选中第一首但不自动播放；
 *   按下 P14 后才开始播放选中的曲目，顺序循环模式下一首播完自动下一首，默认音量 10%。
 */

/*
 * 创建播放器并注册 file source、多格式 decoder 和 MAX98357 sink。
 * 返回 BK_OK 成功；失败会回滚已创建的播放器并返回 BK_FAIL。
 */
bk_err_t audio_player_init(void);

/*
 * 扫描 /sd0 根目录音频文件，串口打印列表并默认选中第一首。
 * 只做扫描和选中，不启动播放，避免上电自动出声。
 * 返回 BK_OK 表示扫描到至少一首；无可用曲目返回 BK_FAIL。
 */
bk_err_t audio_player_scan(void);

/*
 * 上一首（P17 按键触发）。
 * 未开始播放时只移动选中项，不自动播放；播放/暂停中才会切换并播放。
 */
void audio_player_prev(void);

/*
 * 下一首（P16 按键触发）。
 * 未开始播放时只移动选中项，不自动播放；播放/暂停中才会切换并播放。
 */
void audio_player_next(void);

/*
 * 暂停 / 继续播放（P14 按键触发）。
 * 上电未播放时按下会开始播放当前选中曲目；播放中按下暂停；暂停中按下继续。
 */
void audio_player_toggle_pause(void);

// 获取根目录扫描到的曲目总数，用于调试和打印
int audio_player_count(void);

#endif
