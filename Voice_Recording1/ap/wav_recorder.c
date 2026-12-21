/*
 * 标准 16bit PCM WAV 录音存储实现。
 *
 * 数据写入过程：
 *   1. 开始录音时创建 rec_xxxx.wav，先写 44 字节 WAV 头（data size 先填 0）；
 *   2. 录音过程中 PCM 数据先攒在 1024 样本静态缓冲中，满 2048 字节再写一次 VFS，
 *      减少小文件写入次数，避免频繁占用 SD 卡 SPI 总线；
 *   3. 结束录音时刷出剩余样本，lseek 回文件头重写正确的 RIFF/data 长度，
 *      fsync 落盘后关闭文件。
 */
#include "wav_recorder.h"

#include <stdio.h>
#include <string.h>
#include <common/bk_include.h>
#include <os/os.h>
#include <components/log.h>

#include "bk_posix.h"

#define TAG             "WAV_REC"
#define WAV_HEADER_LEN  44
#define PCM_CHUNK_SAMPLES 1024  // 1024 样本 = 2048 字节，16kHz 下约 64ms

static int s_fd = -1;               // 当前录音文件描述符，-1 表示未打开
static bool s_active;               // 是否正在录音
static char s_path[80];             // 当前录音文件完整路径
static int16_t s_pcm_buf[PCM_CHUNK_SAMPLES];  // PCM 攒批缓冲
static uint32_t s_pcm_len;          // 缓冲中已有样本数
static uint32_t s_data_bytes;       // 已写入音频数据字节数，不含 WAV 头

static void put_le16(uint8_t *p, uint16_t val)//小端序写入 16 位整数
{
    p[0] = (uint8_t)(val & 0xFFU);
    p[1] = (uint8_t)((val >> 8) & 0xFFU);
}

static void put_le32(uint8_t *p, uint32_t val)//小端序写入 32 位整数
{
    p[0] = (uint8_t)(val & 0xFFU);
    p[1] = (uint8_t)((val >> 8) & 0xFFU);
    p[2] = (uint8_t)((val >> 16) & 0xFFU);
    p[3] = (uint8_t)((val >> 24) & 0xFFU);
}

/* 生成 44 字节标准 PCM WAV 文件头；data_bytes 为纯 PCM 数据长度 */
static void wav_make_header(uint8_t header[WAV_HEADER_LEN], uint32_t data_bytes)//生成 WAV 文件头
{
    uint32_t byte_rate = WAV_SAMPLE_RATE * WAV_CHANNELS * (WAV_BITS / 8);
    uint16_t block_align = (uint16_t)(WAV_CHANNELS * (WAV_BITS / 8));

    memcpy(header + 0, "RIFF", 4);
    put_le32(header + 4, 36U + data_bytes);
    memcpy(header + 8, "WAVE", 4);
    memcpy(header + 12, "fmt ", 4);
    put_le32(header + 16, 16);              // fmt 子块长度
    put_le16(header + 20, 1);               // 音频格式：1 = PCM
    put_le16(header + 22, WAV_CHANNELS);    // 声道数
    put_le32(header + 24, WAV_SAMPLE_RATE); // 采样率
    put_le32(header + 28, byte_rate);       // 每秒字节数
    put_le16(header + 32, block_align);     // 每帧字节数
    put_le16(header + 34, WAV_BITS);        // 位深
    memcpy(header + 36, "data", 4);
    put_le32(header + 40, data_bytes);      // 数据段长度
}

/* 循环写满 len 字节；VFS write 可能只写一部分，需要累计直到写完 */
static bk_err_t wav_write_all(int fd, const uint8_t *data, uint32_t len)//写入 len 字节数据
{
    uint32_t done = 0;

    while (done < len) {
        ssize_t ret = write(fd, data + done, len - done);

        if (ret <= 0) {
            BK_LOGE(TAG, "write failed, fd=%d, ret=%d\r\n", fd, (int)ret);
            return BK_FAIL;
        }
        done += (uint32_t)ret;
    }
    return BK_OK;
}

/* 把 PCM 攒批缓冲写入文件并累加 data_bytes */
static bk_err_t wav_flush(void)//刷新 PCM 攒批缓冲
{
    bk_err_t ret;

    if (s_pcm_len == 0)
        return BK_OK;

    ret = wav_write_all(s_fd, (const uint8_t *)s_pcm_buf, s_pcm_len * sizeof(int16_t));
    if (ret == BK_OK) {
        s_data_bytes += s_pcm_len * sizeof(int16_t);
        s_pcm_len = 0;
    }
    return ret;
}

/* 目录不存在则创建；已存在直接成功 */
static bk_err_t wav_ensure_dir(const char *path)//确保目录存在
{
    struct stat st;

    if (stat(path, &st) == 0)
        return BK_OK;

    if (mkdir(path, 0) != 0) {
        // 并发或文件系统延迟时再检查一次，确实存在也不算失败
        if (stat(path, &st) == 0)
            return BK_OK;
        BK_LOGE(TAG, "mkdir %s failed\r\n", path);
        return BK_FAIL;
    }

    BK_LOGI(TAG, "mkdir %s ok\r\n", path);
    return BK_OK;
}

/* 从 rec_0001.wav 开始查找第一个不存在的编号 */
static bk_err_t wav_find_name(void)//查找第一个不存在的编号
{
    struct stat st;

    for (uint32_t i = 1; i <= 9999; i++) {
        snprintf(s_path, sizeof(s_path), "%s/rec_%04u.wav", WAV_RECORD_DIR, (unsigned int)i);
        if (stat(s_path, &st) != 0)
            return BK_OK;
    }

    BK_LOGE(TAG, "no free wav file name\r\n");
    return BK_FAIL;
}

bk_err_t wav_recorder_prepare(void)
{
    bk_err_t ret;

    ret = wav_ensure_dir(WAV_RECORD_ROOT_DIR);//确保根目录存在
    if (ret != BK_OK)
        return ret;

    ret = wav_ensure_dir(WAV_RECORD_DIR);//确保子目录存在
    if (ret != BK_OK)
        return ret;

    BK_LOGI(TAG, "record dir ready: %s\r\n", WAV_RECORD_DIR);
    return BK_OK;
}

bk_err_t wav_recorder_start(void)//开始录音
{
    uint8_t header[WAV_HEADER_LEN];
    bk_err_t ret;

    if (s_active) {
        BK_LOGW(TAG, "already recording\r\n");
        return BK_FAIL;
    }

    ret = wav_find_name();
    if (ret != BK_OK)
        return ret;

    s_fd = open(s_path, O_RDWR | O_CREAT | O_TRUNC);
    if (s_fd < 0) {
        BK_LOGE(TAG, "open %s failed, fd=%d\r\n", s_path, s_fd);
        s_fd = -1;
        return BK_FAIL;
    }

    // 先写 data size 为 0 的占位头，结束时再回写最终长度
    wav_make_header(header, 0);
    ret = wav_write_all(s_fd, header, WAV_HEADER_LEN);
    if (ret != BK_OK) {
        close(s_fd);
        s_fd = -1;
        return ret;
    }

    s_pcm_len = 0;
    s_data_bytes = 0;
    s_active = true;
    BK_LOGI(TAG, "create %s\r\n", s_path);
    return BK_OK;
}

bk_err_t wav_recorder_push(const int16_t *pcm, uint32_t frames)
{
    uint32_t offset = 0;

    if (!s_active || pcm == NULL || frames == 0)
        return BK_OK;

    while (offset < frames) {
        uint32_t space = PCM_CHUNK_SAMPLES - s_pcm_len;
        uint32_t cnt = frames - offset;

        if (cnt > space)
            cnt = space;

        memcpy(&s_pcm_buf[s_pcm_len], &pcm[offset], cnt * sizeof(int16_t));
        s_pcm_len += cnt;
        offset += cnt;

        if (s_pcm_len == PCM_CHUNK_SAMPLES) {
            bk_err_t ret = wav_flush();
            if (ret != BK_OK)
                return ret;
        }
    }

    return BK_OK;
}

bk_err_t wav_recorder_stop(void)
{
    uint8_t header[WAV_HEADER_LEN];
    bk_err_t ret;

    if (!s_active || s_fd < 0)
        return BK_FAIL;

    // 先写出最后不足一批的 PCM 数据，再回写最终 WAV 头
    ret = wav_flush();
    if (ret == BK_OK) {
        wav_make_header(header, s_data_bytes);
        if (lseek(s_fd, 0, SEEK_SET) < 0)
            ret = BK_FAIL;
        else
            ret = wav_write_all(s_fd, header, WAV_HEADER_LEN);
    }

    if (fsync(s_fd) != 0 && ret == BK_OK) {
        BK_LOGE(TAG, "fsync failed\r\n");
        ret = BK_FAIL;
    }

    if (close(s_fd) != 0 && ret == BK_OK) {
        BK_LOGE(TAG, "close failed\r\n");
        ret = BK_FAIL;
    }

    s_fd = -1;
    s_active = false;

    if (ret == BK_OK) {
        uint32_t ms = s_data_bytes / (WAV_SAMPLE_RATE * WAV_CHANNELS * (WAV_BITS / 8) / 1000);
        BK_LOGI(TAG, "saved %s, %u bytes, %u ms\r\n",
                s_path, (unsigned int)s_data_bytes, (unsigned int)ms);
    } else {
        BK_LOGE(TAG, "save %s failed\r\n", s_path);
    }

    return ret;
}

bool wav_recorder_is_active(void)
{
    return s_active;
}

const char *wav_recorder_path(void)
{
    return s_path;
}
