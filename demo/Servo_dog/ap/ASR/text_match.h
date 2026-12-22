// ASR 文本匹配接口：从识别结果中提取机器狗控制词条
#ifndef TEXT_MATCH_H
#define TEXT_MATCH_H

#include <stdbool.h>
#include <stdint.h>

/*
 * 在识别文本中查找控制词条。
 * text：FunASR 返回的 UTF-8 文本，可以是一整句长文本；
 * action：匹配成功时输出动作编号（对应 ServoDog_config.c 的 Action_Mode）；
 * keyword：匹配成功时输出命中的词条，可为 NULL；
 * 返回 true 表示匹配成功，false 表示未匹配。
 *
 * 匹配规则：
 *   1. 优先匹配完整词条（长文本中任意位置包含即可）；
 *   2. 完整词条未命中时，按 GB2312 拼音首字母序列匹配，
 *      用于兼容同音字或同首字母但个别字不同的识别结果。
 */
bool text_match_find(const char *text, uint8_t *action, const char **keyword);

#endif
