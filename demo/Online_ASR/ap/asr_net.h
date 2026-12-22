#ifndef ASR_NET_H
#define ASR_NET_H

#include <stdint.h>
#include <stddef.h>
#include <common/bk_err.h>

/*
 * Online_ASR 网络层接口。
 *
 * 负责 WiFi STA 连接、TCP 连接、FunASR multipart 流式上传和 JSON 文本解析，
 * 不关心麦克风底层实现；PCM 数据由主程序通过回调提供。
 */

/*
 * PCM 读取回调：读取 samples 个单声道 16bit 采样填满 buf。
 * 返回 BK_OK 表示读取成功，其他值表示采集失败并中止本次上传。
 */
typedef bk_err_t (*asr_pcm_read_fn)(int16_t *buf, uint32_t samples);

/*
 * 连接 WiFi STA 并等待 DHCP 获取 IP。
 * ssid/password：WiFi 名称和密码（最大长度受 wifi_sta_config_t 限制）。
 * 返回 BK_OK 表示已获取 IP，其他值表示连接失败或 20s 内未获取到 IP。
 */
bk_err_t asr_net_wifi_connect(const char *ssid, const char *password);

/*
 * 建立一次 FunASR 流式识别请求：
 *   1. 连接 server_ip:port；
 *   2. 发送 HTTP 头、multipart 前缀、44 字节 WAV 头；
 *   3. 通过 read_pcm 边采集边发送 PCM，不缓存整段音频；
 *   4. 发送结束边界，读取响应并解析 JSON 中的 text 字段。
 *
 * server_ip/port：FunASR 服务地址，单片机必须填电脑局域网 IP，不能用 localhost；
 * sample_rate：采样率 Hz，本工程固定 16000；
 * pcm_bytes：纯 PCM 数据长度（不含 WAV 头），16bit 单声道每采样 2 字节；
 * chunk_samples：每次回调采集的采样数，最大 512；
 * read_pcm：主程序提供的 PCM 读取回调；
 * text/text_size：识别文本输出缓冲（UTF-8），失败时写入空字符串；
 * 返回 BK_OK 表示请求完成且收到 HTTP 响应，其他值表示网络或协议错误。
 */
bk_err_t asr_net_recognize(const char *server_ip, uint16_t port,
                           uint32_t sample_rate, uint32_t pcm_bytes,
                           uint32_t chunk_samples,
                           asr_pcm_read_fn read_pcm,
                           char *text, size_t text_size);

/*
 * 流式整句上传（HTTP Transfer-Encoding: chunked，不需要预先知道整句长度）：
 *   begin：连接服务器并发送请求头、multipart 前缀和 WAV 头；
 *   write：发送一块 PCM（16bit 单声道）；
 *   end：发送结束边界和 chunked 结束标记，读取响应并解析 text；
 *   abort：异常时关闭连接并清理状态。
 */
bk_err_t asr_net_stream_begin(const char *server_ip, uint16_t port, uint32_t sample_rate);
bk_err_t asr_net_stream_write(const int16_t *pcm, uint32_t samples);
bk_err_t asr_net_stream_end(char *text, size_t text_size);
void asr_net_stream_abort(void);

#endif
