// 语音文本匹配接口：从识别文本中提取机器狗控制词条、动作和语音回复编号
#ifndef TEXT_MATCH_H
#define TEXT_MATCH_H

#include <stdbool.h>
#include <stdint.h>

/* 动作编号 0~9 对应 ServoDog_config.c 的动作，0xFE 表示停止，0xFF 表示无动作只回复语音 */
#define TEXT_MATCH_STOP 0xFE
#define TEXT_MATCH_NONE 0xFF

/*
 * 在识别文本中查找控制词条。
 * text：网页/语音识别得到的 UTF-8 文本，可以是一整句话；
 * action：匹配成功时输出动作编号（TEXT_MATCH_STOP 停止，TEXT_MATCH_NONE 无动作）；
 * audio：匹配成功时输出语音文件编号，0 表示不播放语音；
 * keyword：匹配成功时输出命中的词条，可为 NULL；
 * 返回 true 表示匹配成功，false 表示未匹配。
 *
 * 匹配规则：
 *   1. 把文本和词条都按汉字转成不带声调的拼音音节；
 *   2. 输入中连续出现词条的拼音即命中，因此同音字、同音词都会触发；
 *   3. 同一位置取音节最长的词条，保证“快速前进”“摇摆加速”等长词优先。
 */
bool text_match_find(const char *text, uint8_t *action, uint16_t *audio, const char **keyword);

#endif
