/*
 * MAX98357 I2S 功放输出 sink
 *
 * 数据通路：
 *   解码器 PCM -> raw_stream_write() -> raw_stream -> i2s_stream -> I2S1 -> MAX98357
 *
 * 引脚（I2S_GPIO_GROUP_0 固定映射，由 i2s 驱动内部完成复用）：
 *   GPIO6 -> I2S1_CLK  -> MAX98357 BCLK（位时钟）
 *   GPIO7 -> I2S1_SYNC -> MAX98357 LRC（左右声道时钟）
 *   GPIO9 -> I2S1_DOUT -> MAX98357 DIN（音频数据）
 *   GPIO8 为 I2S1_DIN（麦克风输入），本工程不使用
 *
 * 关键设计：
 *   1. 不重写 I2S 驱动，采样率/位深/声道直接配置给 i2s_stream。
 *   2. SDK 播放器对外音量是 0~100，核心层换算成 0~63 后写入 sink->info.volume，
 *      这里按 0~63 做软件音量缩放（仅 16bit PCM）。
 *   3. 暂停时直接关闭 pipeline：如果只暂停 pipeline，I2S DMA 环形缓冲会继续
 *      循环播放暂停前最后一段数据；继续时按歌曲参数重建 pipeline 即可从新数据继续。
 *   4. 一首歌中途采样率/声道/位深变化（FRAME_INFO_CHANGE）时同样重建 pipeline。
 */

#include "max98357.h"

#include <string.h>
#include <common/bk_include.h>
#include <os/mem.h>
#include <os/os.h>
#include <components/log.h>
#include <components/bk_audio/audio_pipeline/audio_pipeline.h>
#include <components/bk_audio/audio_streams/raw_stream.h>
#include <components/bk_audio/audio_streams/i2s_stream.h>
#include <components/bk_audio_player/bk_audio_player.h>
#include <driver/i2s_types.h>

#include "sink_api.h"
#include "player_mem.h"

#define TAG "MAX98357"

// SDK 播放器核心层音量量程为 0~63（对应 0~100%），软件缩放也使用该量程
static const int vol_max = 63;

// 当前输出的音频参数
typedef struct {
    int rate;           // 采样率，单位 Hz
    int bits;           // 采样位深，16/24/32
    int ch;             // 声道数，1=单声道，2=立体声
    bool opened;        // 当前 pipeline 是否已经打开
} max98357_priv_t;

static audio_pipeline_handle_t s_pipe;      // 播放 pipeline 句柄
static audio_element_handle_t s_raw;        // raw_stream writer 元素
static audio_element_handle_t s_i2s;        // i2s_stream writer 元素
static int s_gain;                          // 软件音量，范围 0~63，63 表示 100%
static bool s_mute;                         // 静音标志，true 时输出全 0 数据

/* ---------- 参数转换 ---------- */

/*
 * 把采样率 Hz 转换成 i2s 驱动使用的枚举值。
 * rate：采样率，单位 Hz。
 * 返回对应 i2s_samp_rate_t；不支持的采样率回退到 44100Hz 并打印警告。
 */
static i2s_samp_rate_t rate_to_enum(int rate)
{
    switch (rate) {
    case 8000:
        return I2S_SAMP_RATE_8000;
    case 8018:
        return I2S_SAMP_RATE_8018;
    case 11025:
        return I2S_SAMP_RATE_11025;
    case 12000:
        return I2S_SAMP_RATE_12000;
    case 16000:
        return I2S_SAMP_RATE_16000;
    case 22050:
        return I2S_SAMP_RATE_22050;
    case 24000:
        return I2S_SAMP_RATE_24000;
    case 32000:
        return I2S_SAMP_RATE_32000;
    case 44100:
        return I2S_SAMP_RATE_44100;
    case 48000:
        return I2S_SAMP_RATE_48000;
    case 88200:
        return I2S_SAMP_RATE_88200;
    case 96000:
        return I2S_SAMP_RATE_96000;
    default:
        BK_LOGW(TAG, "unsupported sample rate %dHz, use 44100Hz\n", rate);
        return I2S_SAMP_RATE_44100;
    }
}

/*
 * 限制 I2S 数据位深为 16/24/32。
 * bits：解码器给出的位深。
 * 返回合法位深；非法值按 16bit 处理，避免写错 I2S 寄存器。
 */
static int clamp_bits(int bits)
{
    if (bits == 16 || bits == 24 || bits == 32)
        return bits;

    return 16;
}

/* ---------- I2S pipeline 管理 ---------- */

/*
 * 关闭并释放当前 I2S pipeline。
 * 无参数、无返回值；副作用：停止 I2S 输出并释放 pipeline/element 资源。
 * 可重复调用，句柄为空时直接跳过。
 */
static void pipe_close(void)
{
    if (s_pipe) {
        audio_pipeline_stop(s_pipe);
        audio_pipeline_wait_for_stop(s_pipe);
        audio_pipeline_terminate(s_pipe);
        // 先反注册，避免 audio_pipeline_deinit 再释放一次 element 造成重复释放
        if (s_raw)
            audio_pipeline_unregister(s_pipe, s_raw);
        if (s_i2s)
            audio_pipeline_unregister(s_pipe, s_i2s);
        audio_pipeline_deinit(s_pipe);
        s_pipe = NULL;
    }

    if (s_raw) {
        audio_element_deinit(s_raw);
        s_raw = NULL;
    }

    if (s_i2s) {
        audio_element_deinit(s_i2s);
        s_i2s = NULL;
    }
}

/*
 * 按 priv 中的采样参数创建并启动 raw_stream + i2s_stream 播放 pipeline。
 * priv：当前 sink 私有参数，成功后会把 priv->opened 置 true。
 * 返回 BK_OK 成功；失败时已回滚释放本次创建的资源，返回 BK_FAIL。
 */
static bk_err_t pipe_open(max98357_priv_t *priv)
{
    audio_pipeline_cfg_t pipe_cfg = DEFAULT_AUDIO_PIPELINE_CONFIG();
    i2s_stream_cfg_t i2s_cfg = DEFAULT_I2S_STREAM_CONFIG();
    raw_stream_cfg_t raw_cfg = RAW_STREAM_CFG_DEFAULT();

    BK_LOGI(TAG, "open pipeline: rate=%dHz, bits=%d, ch=%d\n", priv->rate, priv->bits, priv->ch);

    // pipeline 内部环形缓冲 10KB，用于吸收解码和 I2S 消费之间的抖动
    pipe_cfg.rb_size = 10 * 1024;
    s_pipe = audio_pipeline_init(&pipe_cfg);
    if (!s_pipe)
        return BK_FAIL;

    // I2S group0 对应 P6=BCLK/P7=LRC/P9=DIN，驱动内部会取消 GPIO6/7/8/9 原复用
    i2s_cfg.gpio_group = I2S_GPIO_GROUP_0;
    i2s_cfg.role = I2S_ROLE_MASTER;             // BK7258 产生 BCLK 和 LRC
    i2s_cfg.work_mode = I2S_WORK_MODE_I2S;      // MAX98357 使用标准 I2S 格式
    i2s_cfg.type = AUDIO_STREAM_WRITER;         // 只往 I2S 写数据
    i2s_cfg.channel_id = I2S_CHANNEL_1;
    i2s_cfg.samp_rate = rate_to_enum(priv->rate);
    i2s_cfg.data_length = clamp_bits(priv->bits);
    // 单声道交给 i2s_stream 自动扩展成左右双声道，MAX98357 输出更稳定
    i2s_cfg.pcm_chl_num = (priv->ch == 1) ? 1 : 2;
    // DMA 环形缓冲大小，立体声实际占 buff_size*2 = 8192 字节
    i2s_cfg.buff_size = 4096;
    // 必须等于 buff_size：DMA 每传输 buff_size 字节产生一次完成信号，
    // 每次唤醒处理同样大小的数据，否则环形缓冲只出不进，DMA 会停在暂停地址导致超时
    i2s_cfg.out_block_size = 4096;
    i2s_cfg.out_block_num = 2;
    s_i2s = i2s_stream_init(&i2s_cfg);
    if (!s_i2s)
        goto fail;

    // raw_stream 作为写入口，上层解码数据通过 raw_stream_write 写入环形缓冲
    raw_cfg.type = AUDIO_STREAM_WRITER;
    // 加大到 16KB，吸收 SD 卡偶发读取延迟；按 44.1kHz 立体声 16bit 约 93ms 缓冲
    raw_cfg.out_block_size = 16 * 1024;
    raw_cfg.out_block_num = 1;
    raw_cfg.output_port_type = PORT_TYPE_RB;    // 输出使用 ringbuffer 端口
    s_raw = raw_stream_init(&raw_cfg);
    if (!s_raw)
        goto fail;

    if (audio_pipeline_register(s_pipe, s_raw, "raw_write") != BK_OK)
        goto fail;
    if (audio_pipeline_register(s_pipe, s_i2s, "i2s_out") != BK_OK)
        goto fail;
    if (audio_pipeline_link(s_pipe, (const char *[]){"raw_write", "i2s_out"}, 2) != BK_OK)
        goto fail;
    if (audio_pipeline_run(s_pipe) != BK_OK)
        goto fail;

    priv->opened = true;
    return BK_OK;

fail:
    // 初始化失败回滚：释放已创建的 pipeline 和 element，避免半初始化残留
    BK_LOGE(TAG, "open pipeline failed\n");
    pipe_close();
    return BK_FAIL;
}

/* ---------- sink 回调 ---------- */

/*
 * 打开 MAX98357 sink（播放器每开始一首新歌时调用）。
 * sink_type：必须为 AUDIO_SINK_DEVICE。
 * param：device_sink_param_t，包含解码信息和播放器句柄。
 * sink_pp：输出新创建的 sink 对象。
 * 返回 AUDIO_PLAYER_OK 成功；参数错误返回 AUDIO_PLAYER_INVALID，内存/打开失败返回错误码。
 */
static int max98357_sink_open(audio_sink_type_t sink_type, void *param, bk_audio_player_sink_t **sink_pp)
{
    device_sink_param_t *dev = (device_sink_param_t *)param;
    bk_audio_player_sink_t *sink;
    max98357_priv_t *priv;
    audio_info_t *info;
    int vol;

    if (sink_type != AUDIO_SINK_DEVICE || !dev || !dev->info || !dev->player || !sink_pp)
        return AUDIO_PLAYER_INVALID;

    info = dev->info;
    sink = audio_sink_new(sizeof(max98357_priv_t));
    if (!sink)
        return AUDIO_PLAYER_NO_MEM;

    priv = (max98357_priv_t *)sink->sink_priv;
    // 解码器未给出有效参数时使用常见默认值，避免除零或 I2S 配置非法
    priv->rate = (info->sample_rate > 0) ? info->sample_rate : 44100;
    priv->bits = clamp_bits(info->sample_bits);
    priv->ch = (info->channel_number > 0) ? info->channel_number : 2;
    priv->opened = false;

    // 播放器音量 0~100 换算到 sink 内部 0~63 量程
    vol = bk_audio_player_get_volume(dev->player);
    if (vol < 0)
        vol = 0;
    if (vol > 100)
        vol = 100;
    s_gain = vol * vol_max / 100;
    s_mute = false;

    // 同步给核心层，后续 SET_VOLUME 控制和暂停/恢复都基于这些参数
    sink->info.sampRate = priv->rate;
    sink->info.bitsPerSample = priv->bits;
    sink->info.nChans = priv->ch;
    sink->info.volume = s_gain;

    if (pipe_open(priv) != BK_OK) {
        // 打开失败要释放刚分配的 sink，避免每次失败泄漏一块内存
        player_free(sink);
        return AUDIO_PLAYER_ERR;
    }

    *sink_pp = sink;
    return AUDIO_PLAYER_OK;
}

/*
 * 关闭 MAX98357 sink（切歌或停止播放时调用）。
 * sink：当前 sink；由核心层在回调返回后释放内存。
 * 返回 AUDIO_PLAYER_OK。
 * 副作用：停止并销毁 I2S pipeline。
 */
static int max98357_sink_close(bk_audio_player_sink_t *sink)
{
    max98357_priv_t *priv = sink ? (max98357_priv_t *)sink->sink_priv : NULL;

    pipe_close();
    if (priv)
        priv->opened = false;

    BK_LOGI(TAG, "sink closed\n");
    return AUDIO_PLAYER_OK;
}

/*
 * 向 I2S 输出一段解码后的 PCM 数据。
 * sink：sink 句柄；buffer/len：PCM 数据和字节数。
 * 返回实际写入字节数；返回 <=0 会被播放器判定为输出失败并切下一首。
 * 副作用：会原地修改 buffer 中的 16bit 采样值做软件音量缩放或静音清零。
 */
static int max98357_sink_write(bk_audio_player_sink_t *sink, char *buffer, int len)
{
    max98357_priv_t *priv = sink ? (max98357_priv_t *)sink->sink_priv : NULL;

    // 暂停/切换瞬间 sink 可能已关闭，返回 0 让播放器停止当前输出而不是访问空指针
    if (!priv || !priv->opened || !s_raw)
        return 0;

    if (s_mute) {
        // 静音时写入全 0 PCM，保持 I2S 时钟继续走，避免 MAX98357 出现爆音
        memset(buffer, 0, len);
        return raw_stream_write(s_raw, buffer, len);
    }

    // 16bit PCM 每个采样 2 字节，按 0~63 音量线性缩放；其他位深直接输出
    if (s_gain < vol_max && clamp_bits(priv->bits) == 16) {
        int16_t *pcm = (int16_t *)buffer;
        for (int i = 0; i < len / 2; i++)
            pcm[i] = (int16_t)(pcm[i] * s_gain / vol_max);
    }

    return raw_stream_write(s_raw, buffer, len);
}

/*
 * 处理播放器核心层发来的 sink 控制命令。
 * sink：sink 句柄；control：命令类型。
 * 返回 AUDIO_PLAYER_OK；sink 为空返回 AUDIO_PLAYER_INVALID，重建 pipeline 失败返回错误码。
 * 副作用：可能关闭或重建 I2S pipeline。
 */
static int max98357_sink_control(bk_audio_player_sink_t *sink, audio_sink_control_t control)
{
    max98357_priv_t *priv = sink ? (max98357_priv_t *)sink->sink_priv : NULL;

    if (!priv)
        return AUDIO_PLAYER_INVALID;

    switch (control) {
    case AUDIO_SINK_MUTE:
        // 停止或切歌前核心层先静音，这里只置标志，下一段数据写全 0
        s_mute = true;
        break;

    case AUDIO_SINK_UNMUTE:
        s_mute = false;
        break;

    case AUDIO_SINK_SET_VOLUME:
        // 核心层已经把音量换算成 0~63 写入 sink->info.volume
        s_gain = sink->info.volume;
        if (s_gain < 0)
            s_gain = 0;
        if (s_gain > vol_max)
            s_gain = vol_max;
        break;

    case AUDIO_SINK_PAUSE:
        // 停掉 I2S 并销毁 pipeline，避免 DMA 缓冲循环播放暂停前的残留数据
        pipe_close();
        priv->opened = false;
        break;

    case AUDIO_SINK_RESUME:
        // 暂停时 pipeline 已释放，继续播放按原参数重新创建
        if (!priv->opened) {
            if (pipe_open(priv) != BK_OK)
                return AUDIO_PLAYER_ERR;
        }
        break;

    case AUDIO_SINK_FRAME_INFO_CHANGE:
        // 同一首歌中途采样率/声道/位深变化时，按新参数重建 pipeline
        if (priv->rate == sink->info.sampRate && priv->bits == sink->info.bitsPerSample
            && priv->ch == sink->info.nChans)
            break;

        pipe_close();
        priv->opened = false;
        if (sink->info.sampRate > 0)
            priv->rate = sink->info.sampRate;
        priv->bits = clamp_bits(sink->info.bitsPerSample);
        priv->ch = (sink->info.nChans > 0) ? sink->info.nChans : 2;
        if (pipe_open(priv) != BK_OK)
            return AUDIO_PLAYER_ERR;
        break;

    default:
        break;
    }

    return AUDIO_PLAYER_OK;
}

static const bk_audio_player_sink_ops_t max98357_sink_ops = {
    .open = max98357_sink_open,
    .write = max98357_sink_write,
    .control = max98357_sink_control,
    .close = max98357_sink_close,
};

const bk_audio_player_sink_ops_t *max98357_get_sink_ops(void)
{
    return &max98357_sink_ops;
}
