#ifndef WAV_RECORDER_H
#define WAV_RECORDER_H

#include <stdint.h>
#include <stdbool.h>
#include <common/bk_include.h>
#include "bk_partition.h"

/*
 * 标准 16bit PCM WAV 录音存储模块。
 *
 * 录音保存目录：
 *   电脑查看 SD 卡：\Edge_Impulse\Audio
 *   VFS 完整路径：  /sd0/Edge_Impulse/Audio
 *   最终文件示例：  /sd0/Edge_Impulse/Audio/rec_0001.wav
 * 自动选择第一个不存在的 rec_xxxx.wav 编号，避免覆盖旧录音。
 * 录音格式：16000Hz、单声道、16bit 有符号 PCM、小端字节序。
 */

#define WAV_RECORD_ROOT_DIR     PATH_SD_FILE("Edge_Impulse")
#define WAV_RECORD_DIR          PATH_SD_FILE("Edge_Impulse/Audio")

#define WAV_SAMPLE_RATE     16000
#define WAV_CHANNELS        1
#define WAV_BITS            16

/*
 * 初始化存储目录：创建 /sd0/Edge_Impulse 和 /sd0/Edge_Impulse/Audio。
 * 返回 BK_OK 成功，BK_FAIL 表示目录创建或访问失败。
 */
bk_err_t wav_recorder_prepare(void);

/*
 * 开始一段新录音：查找未占用的文件名、创建文件并写入占位 WAV 头。
 * 返回 BK_OK 成功，其他值表示文件创建或写入失败。
 */
bk_err_t wav_recorder_start(void);

/*
 * 追加一段单声道 16bit PCM 数据。
 * pcm：PCM 样本首地址；frames：样本数（每个样本 2 字节）。
 * 返回 BK_OK 成功，其他值表示 SD 卡写入失败。
 */
bk_err_t wav_recorder_push(const int16_t *pcm, uint32_t frames);

/*
 * 结束当前录音：刷出剩余数据、回写最终 WAV 头（数据长度）、fsync 并关闭文件。
 * 返回 BK_OK 成功，其他值表示保存过程中有错误。
 */
bk_err_t wav_recorder_stop(void);

/* 当前是否处于录音状态 */
bool wav_recorder_is_active(void);

/* 返回当前录音文件完整路径，尚未开始录音时返回空字符串 */
const char *wav_recorder_path(void);

#endif
