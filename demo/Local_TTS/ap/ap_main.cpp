/*
 * BK7258 端侧离线 TTS 播放（ltvox U16 模型移植版）
 *
 * 数据链路：
 *   串口输入 UTF-8 文本（AP UART0，P10/P11，115200）
 *   -> text8/live8 文本前端 -> acoustic8 声学模型 -> voice16 声码器
 *   -> 每 200 样本 PCM16(16kHz) 回调 -> MAX98357 I2S(group0 P6/P7/P9) 播放
 *
 * 模型文件（acoustic.shared / vocoder16.bin / speech16.lex / 3 个音色）
 * 通过 assets.S 的 .incbin 放在 AP Flash 只读段，XIP 直接读取；
 * 推理 scratch 与声码器缓存从 PSRAM 分配，避免占满 AP SRAM。
 */
extern "C" {
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include <os/mem.h>
#include <driver/uart.h>
}
#include <string.h>
#include <stdio.h>

#include "max98357.h"
#include "tts/engine/live8.h"
#include "tts/engine/stream8.h"
#include "tts/engine/tri_voice.h"
#include "tts/rt/c3_arena.h"

static char s_tag[] = "LocalTTS";
#define TAG s_tag

#define CMD_UART_ID     UART_ID_0
#define CMD_UART_BAUD   115200
#define LINE_MAX        512

extern "C" const uint8_t ch8_acoustic[], ch8_acoustic_end[];
extern "C" const uint8_t ch8_vocoder[], ch8_vocoder_end[];
extern "C" const uint8_t ch8_lex[], ch8_lex_end[];

static uint8_t *s_arena;        /* ch8_say_utf8 推理 scratch（PSRAM，8 字节对齐） */
static uint32_t s_samples;      /* 本次合成输出的 PCM 样本数 */

/* 整句 PCM 先缓存在 PSRAM，合成完再统一播，避免合成慢于实时造成断续 */
#define PCM_BUF_SAMPLES  160000      /* 10s @16kHz mono PCM16 = 320KB */
static int16_t *s_pcm_buf;
static uint32_t s_pcm_len;

/* 命令串口（AP UART0）初始化：8N1，接收中断 + SDK 软件 FIFO */
static void cmd_uart_init(void)
{
    uart_config_t cfg;

    os_memset(&cfg, 0, sizeof(cfg));
    cfg.baud_rate = CMD_UART_BAUD;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_NONE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_FLOWCTRL_DISABLE;
    cfg.src_clk = UART_SCLK_XTAL_26M;
    cfg.rx_dma_en = UART_DMA_DISABLE;
    cfg.tx_dma_en = UART_DMA_DISABLE;

    bk_uart_driver_init();
    bk_uart_init(CMD_UART_ID, &cfg);
    bk_uart_set_enable_rx(CMD_UART_ID, true);
    bk_uart_enable_rx_interrupt(CMD_UART_ID);
}

static void cmd_puts(const char *s)
{
    bk_uart_write_bytes(CMD_UART_ID, (const uint8_t *)s, (uint32_t)strlen(s));
}

/* 读一个字节，timeout_ms 内无数据返回 0 */
static int cmd_getc(uint8_t *c, uint32_t timeout_ms)
{
    return bk_uart_read_bytes(CMD_UART_ID, c, 1, timeout_ms) > 0 ? 1 : 0;
}

static int pcm_flush(void)
{
    int written = max98357_write_pcm(s_pcm_buf, s_pcm_len, 1);

    if (written != (int)s_pcm_len)
        return -1;
    s_pcm_len = 0;
    return 0;
}

/* 合成回调：把 200 样本 mono PCM 追加到 PSRAM 缓冲，满了先播已缓存部分 */
static int pcm_sink(void *user, const int16_t *pcm, int samples)
{
    (void)user;
    s_samples += (uint32_t)samples;
    while (samples > 0) {
        uint32_t room = PCM_BUF_SAMPLES - s_pcm_len;
        uint32_t n = (uint32_t)samples < room ? (uint32_t)samples : room;

        memcpy(&s_pcm_buf[s_pcm_len], pcm, n * sizeof(int16_t));
        s_pcm_len += n;
        pcm += n;
        samples -= (int)n;
        if (s_pcm_len == PCM_BUF_SAMPLES && pcm_flush() != 0)
            return -1;
    }
    return 0;
}

/* 播放一段 440Hz 测试音 0.5 秒，用于确认 I2S 功放通路 */
static void play_tone(void)
{
    static int16_t buf[200];
    const int period = 36;      /* 16kHz / 440Hz ≈ 36.36 */
    static const int16_t wave[36] = {
        0, 569, 1130, 1677, 2203, 2702, 3168, 3595, 3978, 4313, 4595, 4822, 4991, 5100, 5147, 5133,
        5058, 4924, 4734, 4493, 4207, 3882, 3526, 3145, 2747, 2341, 1934, 1534, 1150, 789, 459, 167,
        -83, -321, -532, -703
    };

    for (int i = 0; i < 200; i++)
        buf[i] = wave[i % period];
    for (int k = 0; k < 40; k++)        /* 40 * 200 / 16000 = 0.5s */
        max98357_write_pcm(buf, 200, 1);
    max98357_drain();
    cmd_puts("TONE done\r\n");
    BK_LOGI(TAG, "tone done\r\n");
}

/* 合成并播放一行 UTF-8 文本；返回 0 成功，负值为引擎错误码 */
static int speak_text(const char *text, size_t len)
{
    const Ch8Voice voice = {
        ch8_acoustic, (size_t)(ch8_acoustic_end - ch8_acoustic),
        ch8_vocoder, (size_t)(ch8_vocoder_end - ch8_vocoder),
        ch8_lex, (size_t)(ch8_lex_end - ch8_lex)
    };
    Ch8Utterance stat = {0};
    uint32_t t0, t1;
    int rc;

    s_samples = 0;
    s_pcm_len = 0;
    t0 = rtos_get_time();
    rc = ch8_say_utf8(&voice, text, len, 3, s_arena, C3_WORK_BYTES, pcm_sink, NULL, &stat);
    t1 = rtos_get_time();
    if (rc == 0) {
        uint32_t synth_ms = t1 - t0;
        uint32_t rtf = stat.samples ? (uint32_t)((uint64_t)synth_ms * 1000 * 16 / stat.samples) : 0;
        char msg[160];

        if (s_pcm_len && pcm_flush() != 0)
            BK_LOGW(TAG, "pcm flush failed\r\n");
        max98357_drain();       /* 等最后缓冲的 PCM 播放完 */
        snprintf(msg, sizeof(msg), "SAY ok samples=%u synth=%ums rtf_x1000=%u\r\n",
                 (unsigned)stat.samples, (unsigned)synth_ms, (unsigned)rtf);
        cmd_puts(msg);
        BK_LOGI(TAG, "%s", msg);
    } else {
        BK_LOGW(TAG, "SAY fail rc=%d\r\n", rc);
        cmd_puts("SAY fail\r\n");
    }
    return rc;
}

static void print_help(void)
{
    cmd_puts("commands:\r\n"
             "  <UTF-8 text>    synthesize and play (e.g. 你好，欢迎使用离线语音合成)\r\n"
             "  [01]/[02]/[03]  switch voice before phrase\r\n"
             "  /voice 1|2|3    select default voice\r\n"
             "  /vol 0..127     set volume\r\n"
             "  /tone           play 440Hz test tone\r\n"
             "  /help           show this help\r\n");
}

extern "C" int main(void)
{
    char line[LINE_MAX + 1];
    size_t count = 0;
    bool bad = false;
    unsigned voice = 1;

    bk_init();
    BK_LOGI(TAG, "READY: BK7258 local TTS (ltvox U16) + MAX98357\r\n");

    /* 模型与缓冲区检查 */
    BK_LOGI(TAG, "assets: acoustic=%u vocoder=%u lex=%u\r\n",
            (unsigned)(ch8_acoustic_end - ch8_acoustic),
            (unsigned)(ch8_vocoder_end - ch8_vocoder),
            (unsigned)(ch8_lex_end - ch8_lex));
    BK_LOGI(TAG, "voice_bytes=%u work_bytes=%u sample_rate=%d\r\n",
            (unsigned)ch8_voice_bytes(), (unsigned)C3_WORK_BYTES, ch8_sample_rate());

    /* PSRAM 分配：推理 arena、声码器面板缓存、整句 PCM 缓冲（各多留 64 字节做对齐） */
    s_arena = (uint8_t *)psram_malloc(C3_WORK_BYTES + 64);
    ch8_voc_buf = (uint8_t *)psram_malloc(C3_WORK_OFFSET + 64);
    s_pcm_buf = (int16_t *)psram_malloc(PCM_BUF_SAMPLES * sizeof(int16_t));
    if (!s_arena || !ch8_voc_buf || !s_pcm_buf) {
        BK_LOGE(TAG, "psram alloc failed: arena=%p voc=%p pcm=%p\r\n",
                s_arena, ch8_voc_buf, s_pcm_buf);
        return 0;
    }
    s_arena = (uint8_t *)(((uintptr_t)s_arena + 7) & ~(uintptr_t)7);
    ch8_voc_buf = (uint8_t *)(((uintptr_t)ch8_voc_buf + 15) & ~(uintptr_t)15);

    if (ch8_voice_select(voice) != 0)
        BK_LOGW(TAG, "voice select %u failed\r\n", voice);

    cmd_uart_init();
    BK_LOGI(TAG, "cmd UART%d (P10/P11) %d bps ready\r\n", CMD_UART_ID, CMD_UART_BAUD);

    if (max98357_open(16000) != BK_OK) {
        BK_LOGE(TAG, "max98357 open failed\r\n");
    } else {
        BK_LOGI(TAG, "MAX98357 ready: I2S group0 P6=BCLK P7=LRC P9=DIN 16kHz\r\n");
    }

    cmd_puts("\r\nBK7258 Local TTS ready. Type UTF-8 text and press Enter.\r\n");
    print_help();
    cmd_puts("TTS> ");

    while (1) {
        uint8_t c;

        if (!cmd_getc(&c, 50))
            continue;

        if (c == '\r' || c == '\n') {
            if (!count && !bad)
                continue;
            cmd_puts("\r\n");
            if (bad) {
                cmd_puts("REJECT line too long or invalid\r\n");
                BK_LOGW(TAG, "reject line\r\n");
            } else {
                line[count] = 0;
                if (line[0] == '/') {
                    if (!strncmp(line, "/voice ", 7) && line[7] >= '1' && line[7] <= '3' && !line[8]) {
                        voice = (unsigned)(line[7] - '0');
                        ch8_voice_select(voice);
                        BK_LOGI(TAG, "voice=%u\r\n", voice);
                        cmd_puts("voice selected\r\n");
                    } else if (!strncmp(line, "/vol ", 5)) {
                        unsigned v = 0;
                        for (const char *p = line + 5; *p >= '0' && *p <= '9'; p++)
                            v = v * 10 + (unsigned)(*p - '0');
                        max98357_set_volume((uint8_t)(v > 127 ? 127 : v));
                        BK_LOGI(TAG, "volume=%u\r\n", v > 127 ? 127 : v);
                        cmd_puts("volume set\r\n");
                    } else if (!strcmp(line, "/tone")) {
                        play_tone();
                    } else if (!strcmp(line, "/help")) {
                        print_help();
                    } else {
                        cmd_puts("unknown command, try /help\r\n");
                    }
                } else {
                    BK_LOGI(TAG, "SAY text(%u bytes)\r\n", (unsigned)count);
                    speak_text(line, count);
                }
            }
            count = 0;
            bad = false;
            cmd_puts("TTS> ");
        } else if (c == 0x08 || c == 0x7f) {
            if (count) {
                count--;
                cmd_puts("\b \b");
            }
        } else if (c >= 0x20 || c == '\t') {
            if (count < LINE_MAX) {
                line[count++] = (char)c;
                bk_uart_write_bytes(CMD_UART_ID, &c, 1);    /* 回显到命令串口 */
            } else {
                bad = true;
            }
        }
    }
    return 0;
}
