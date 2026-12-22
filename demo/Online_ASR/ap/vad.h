#ifndef VAD_H
#define VAD_H

#include <stdint.h>
#include <stddef.h>
#include <common/bk_err.h>

/*
 * 语音端点检测 + 整句流式上传：
 *   1. 持续读取麦克风 20ms PCM，按能量判断说话开始；
 *   2. 检测到说话后带上 300ms 前置音频，边采集边通过 HTTP chunked 上传；
 *   3. 停顿约 700ms 或达到最大 15s 后结束整句，读取识别文本；
 *   4. 返回 BK_OK 表示完成一次识别，text 中为识别结果（可能为空字符串）。
 */
bk_err_t vad_run_once(const char *server_ip, uint16_t port, uint32_t sample_rate,
                      char *text, size_t text_size);

#endif
