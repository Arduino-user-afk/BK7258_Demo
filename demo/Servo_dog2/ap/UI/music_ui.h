// OLED 音乐界面：顶部歌曲名居中/超长滚动 + 下方 32 段频谱
#ifndef __MUSIC_UI_H__
#define __MUSIC_UI_H__

/* 初始化 OLED 并创建界面刷新任务，需在 spectrum_init() 和 audio_player_init() 后调用 */
void music_ui_init(void);

#endif
