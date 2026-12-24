// SD 卡 MP3 音乐播放控制接口（扫描根目录、播放/暂停/切歌/进度/音量/模式）
#ifndef __AUDIO_PLAYER_H__
#define __AUDIO_PLAYER_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 初始化播放任务、状态锁并尝试挂载 SD 卡，需在 spectrum_init() 后调用 */
void audio_player_init(void);

/*
 * 重新扫描 /sd0 根目录下的 MP3 文件。
 * 返回扫描到的曲目数量；正在播放或暂停时不打断当前播放，直接返回现有数量。
 */
int audio_player_rescan(void);

/* 播放指定文件名的曲目，name 为 /sd0 下的文件名，例如 "晴天.mp3" */
bool audio_player_play_file(const char *name);

/* 暂停当前曲目，保留播放位置 */
bool audio_player_pause(void);

/* 继续播放：暂停中继续，停止状态则从头播放当前选中曲目 */
bool audio_player_resume(void);

/* 停止并清除当前选中曲目 */
bool audio_player_stop(void);

/* 跳转到当前曲目进度，ratio 范围 0~100 对应 0%~100% */
bool audio_player_seek(uint32_t ratio);

/* 设置网页音量，level 范围 0~100 */
bool audio_player_set_volume(uint8_t level);

/* 设置播放模式：0=顺序，1=单曲，2=随机 */
bool audio_player_set_mode(uint8_t mode);

/*
 * 生成网页曲目列表 JSON。
 * 返回写入的 JSON 长度（不含结尾 '\0'），空间不足时截断并返回 -1。
 */
int audio_player_list_json(char *buf, size_t size);

/*
 * 生成当前播放状态 JSON。
 * 返回写入的 JSON 长度（不含结尾 '\0'），空间不足时截断并返回 -1。
 */
int audio_player_state_json(char *buf, size_t size);

/*
 * 获取当前选中曲目文件名，供 OLED 标题显示。
 * 返回 true 表示有选中曲目，false 表示没有。
 */
bool audio_player_get_current(char *name, size_t size);

#endif
