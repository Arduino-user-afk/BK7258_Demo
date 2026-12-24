// SD 卡 MP3 音乐/语音播放控制接口
#ifndef __AUDIO_PLAYER_H__
#define __AUDIO_PLAYER_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 初始化播放任务、状态锁并扫描 /sd0 根目录 MP3，需在 spectrum_init() 后调用 */
void audio_player_init(void);

/* 按文件名前缀编号查找并播放语音，语音会打断当前音乐并保持暂停 */
bool audio_player_play(uint16_t id);

/* 下载并播放指定小时的整点报时，hour 范围为 0~23 */
bool audio_player_play_hourly_chime(uint8_t hour);

/* 重新扫描 /sd0 根目录下的 MP3 文件，返回曲目数量 */
int audio_player_rescan(void);

/* 播放指定 UTF-8 文件名的曲目 */
bool audio_player_play_file(const char *name);

bool audio_player_pause(void);
bool audio_player_resume(void);
bool audio_player_stop(void);
bool audio_player_seek(uint32_t ratio);
bool audio_player_set_volume(uint8_t level);
bool audio_player_set_mode(uint8_t mode);

/* 音乐是否处于播放状态（暂停/语音播放/停止时返回 false），供 OLED 界面抢占表情显示 */
bool audio_player_is_active(void);

/* 生成网页曲目列表 JSON */
int audio_player_list_json(char *buf, size_t size);

/* 生成当前播放状态 JSON */
int audio_player_state_json(char *buf, size_t size);

/* 获取当前选中曲目 UTF-8 文件名，供 OLED 标题显示 */
bool audio_player_get_current(char *name, size_t size);

#endif
