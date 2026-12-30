/*
 * A2DP Sink：手机作为蓝牙音源，BK7258 接收 SBC 音频并实时输出到 MAX98357。
 *
 * 数据流：
 *   手机 A2DP 编码帧
 *     -> media_data_ind() 拷贝进消息队列（蓝牙回调上下文）
 *     -> s_a2dp_main() 按帧写入 ring_buffer_node 缓存
 *     -> s_speaker_task() 取出 SBC 帧解码为 16bit PCM
 *     -> max98357_write_pcm() 写入 I2S group0 TX 送 MAX98357 播放
 *
 * 控制流：
 *   - 手机播放/暂停 -> A2DP audio state STARTED/SUSPEND -> 启动/停止扬声器任务；
 *   - 手机音量调节 -> AVRCP TG 绝对音量 -> 更新 MAX98357 数字音量并保存；
 *   - 断开/重连由 bt_manager.c 负责。
 */

#include <components/system.h>
#include <os/os.h>
#include <os/mem.h>
#include <os/str.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>

#include "components/bluetooth/bk_dm_bluetooth_types.h"
#include "components/bluetooth/bk_dm_bt_types.h"
#include "components/bluetooth/bk_dm_bt.h"
#include "components/bluetooth/bk_dm_a2dp_types.h"
#include "components/bluetooth/bk_dm_a2dp.h"
#include "components/bluetooth/bk_dm_gap_bt.h"
#include "components/bluetooth/bk_dm_avrcp.h"

#include <driver/sbc_types.h>
#include <driver/sbc.h>

#include "bluetooth_player_config.h"
#include "bt_manager.h"
#include "storage/bluetooth_storage.h"
#include "ring_buffer_node.h"
#include "max98357.h"
#include "a2dp_sink.h"

#define TAG "a2dp_sink"

#define LOGI(...) BK_LOGI(TAG, ##__VA_ARGS__)
#define LOGW(...) BK_LOGW(TAG, ##__VA_ARGS__)
#define LOGE(...) BK_LOGE(TAG, ##__VA_ARGS__)
#define LOGD(...) BK_LOGD(TAG, ##__VA_ARGS__)

#define CODEC_AUDIO_SBC                       0x00U
#define A2DP_SBC_CHANNEL_MONO                 0x08U
#define A2DP_SBC_CHANNEL_DUAL                 0x04U
#define A2DP_SBC_CHANNEL_STEREO               0x02U
#define A2DP_SBC_CHANNEL_JOINT_STEREO         0x01U

#define AVRCP_PASSTHROUGH_TIMEOUT_MS          2000
#define AVRCP_CONNECT_DELAY_MS                300

enum {
    MSG_NULL = 0,
    MSG_START,          // 开始播放，msg.data 为协商后的 A2DP codec 信息
    MSG_STOP,           // 暂停/断开，停止扬声器并释放解码缓存
    MSG_DATA,           // 收到一包 A2DP 编码数据，msg.data 为原始数据
};

// 蓝牙回调与 A2DP 管理任务之间的消息体
typedef struct {
    uint8_t type;       // 消息类型 MSG_START/MSG_STOP/MSG_DATA
    uint16_t len;       // data 指向数据的有效长度，单位字节
    char *data;         // 堆上分配的数据：codec 信息或一包编码帧，消费后 os_free
} a2dp_msg_t;

static bk_a2dp_mcc_t s_codec;               // 当前协商的 A2DP codec 信息
static beken_queue_t s_msg_q;               // 蓝牙回调 -> A2DP 管理任务的消息队列
static beken_thread_t s_task;               // A2DP 管理任务句柄

static sbcdecodercontext_t s_sbc;           // SBC 解码器上下文
static RingBufferNodeContext s_nodes;       // 编码帧节点环形缓存
static uint8_t *s_cache;                    // 编码帧缓存首地址（堆内存）
static uint16_t s_frame_len;                // 单帧 SBC 编码长度，单位字节
static volatile uint8_t s_started;          // 1=音频流已开始，0=暂停或已停止，跨任务读写需 volatile

static beken_thread_t s_speaker;            // 解码 + MAX98357 输出任务句柄
static beken_semaphore_t s_speaker_sema;    // 有新编码帧时唤醒扬声器任务
static beken_semaphore_t s_speaker_exit_sema; // 扬声器任务退出同步信号量

static uint8_t s_volume = DEFAULT_A2DP_VOLUME; // AVRCP 音量 0~127
static beken_semaphore_t s_bt_init_sema;    // 等待 A2DP profile 初始化完成
static beken_semaphore_t s_avrcp_sema;      // 等待 passthrough 响应（预留）
static uint8_t s_a2dp_state;                // A2DP 连接状态：0 断开，1 已连接
static uint8_t s_avrcp_state;               // AVRCP CT 连接状态：0 断开，1 已连接
static uint8_t s_remote_bda[6];             // 当前连接手机的蓝牙地址（小端序）
static uint8_t s_tg_noti;                   // AVRCP TG 已注册的通知事件位图
static uint8_t s_drop_logged;               // 本轮播放是否已经打印过缓存满日志，避免刷屏
static beken2_timer_t s_avrcp_tmr;          // A2DP 连接后延迟连接 AVRCP 的定时器
static bk_a2dp_audio_state_t s_audio_state = BK_A2DP_AUDIO_STATE_SUSPEND; // 音频流状态

// 扬声器任务入口前置声明，供 speaker_task_init() 创建线程使用
static void s_speaker_task(void *arg);

/* ---------- 工具函数 ---------- */

/*
 * 将 A2DP 协商的 SBC 采样率转换为 Hz。
 * 兼容结构体中直接存 Hz 或存枚举位掩码两种表示。
 */
static uint32_t sbc_rate_to_hz(uint32_t rate)
{
    if (rate >= 8000)
        return rate;

    switch (rate) {
    case BK_A2DP_SBC_SAMPLE_FREQ_16000:
        return 16000;
    case BK_A2DP_SBC_SAMPLE_FREQ_32000:
        return 32000;
    case BK_A2DP_SBC_SAMPLE_FREQ_44100:
        return 44100;
    case BK_A2DP_SBC_SAMPLE_FREQ_48000:
        return 48000;
    default:
        return 44100;
    }
}

/*
 * 根据 A2DP 协商的 SBC 参数计算单个 SBC 帧长度。
 * codec：A2DP 协商后的 codec 信息，使用其中的 sbc_codec 字段。
 * 返回值：单帧编码字节数。
 * 说明：公式来自 A2DP SBC 协议：4 字节帧头 + 缩放因子 + 子带采样数据。
 */
static uint16_t sbc_frame_length(const bk_a2dp_mcc_t *codec)
{
    uint8_t mode = codec->cie.sbc_codec.channel_mode;   // 单声道/双声道/立体声/联合立体声
    uint8_t ch = codec->cie.sbc_codec.channels;         // 声道数 1 或 2
    uint8_t sub = codec->cie.sbc_codec.subbands;        // 子带数 4 或 8
    uint8_t blocks = codec->cie.sbc_codec.block_len;    // 每个 SBC 帧的 block 数
    uint8_t bitpool = codec->cie.sbc_codec.bit_pool;    // bitpool 参数
    uint16_t len;

    if (mode == A2DP_SBC_CHANNEL_MONO || mode == A2DP_SBC_CHANNEL_DUAL) {
        // 单声道或双声道独立编码：每个声道占用 blocks * bitpool bit
        len = 4 + ((4 * sub * ch) >> 3) + ((blocks * ch * bitpool + 7) >> 3);
    } else if (mode == A2DP_SBC_CHANNEL_STEREO) {
        // 普通立体声：左右声道共享 blocks * bitpool bit
        len = 4 + ((4 * sub * ch) >> 3) + ((blocks * bitpool + 7) >> 3);
    } else {
        // 联合立体声：额外增加 subbands bit 的联合编码开销
        len = 4 + ((4 * sub * ch) >> 3) + ((sub + blocks * bitpool + 7) >> 3);
    }

    return len;
}

/*
 * AVRCP 延迟连接定时器回调。
 * 作用：A2DP 连接后稍等 300ms 再发起 AVRCP 连接，避免同时建链导致手机侧忙。
 * 副作用：销毁一次性定时器；若 AVRCP 尚未连接则向当前手机发起连接。
 */
static void avrcp_connect_timer_cb(void *param, unsigned int ulparam)
{
    rtos_deinit_oneshot_timer(&s_avrcp_tmr);
    if (!s_avrcp_state)
        bk_bt_avrcp_connect(bt_manager_get_connected_device());
}

/*
 * 发起 A2DP 连接（供 bt_manager 回连流程调用）。
 * remote_addr：目标手机蓝牙地址。
 * 副作用：向协议栈发起 ACL/A2DP Sink 连接。
 */
static void a2dp_connect_cb(uint8_t *remote_addr)
{
    int ret = bk_bt_a2dp_sink_connect(remote_addr);

    if (ret)
        LOGE("a2dp sink connect request failed, ret=%d\n", ret);
}

/*
 * 断开 A2DP 连接（供 bt_manager 主动断开流程调用）。
 * remote_addr：要断开的手机地址。
 * 副作用：向协议栈发起 A2DP 断开。
 */
static void a2dp_disconnect_cb(uint8_t *remote_addr)
{
    bk_bt_a2dp_sink_disconnect(remote_addr);
}

/*
 * 停止回连相关等待（供 bt_manager 在进入配对模式时调用）。
 * 副作用：停止并销毁 AVRCP 延迟连接定时器。
 */
static void a2dp_stop_connect_cb(void)
{
    if (rtos_is_oneshot_timer_init(&s_avrcp_tmr)) {
        if (rtos_is_oneshot_timer_running(&s_avrcp_tmr))
            rtos_stop_oneshot_timer(&s_avrcp_tmr);
        rtos_deinit_oneshot_timer(&s_avrcp_tmr);
    }
}

/*
 * 启动 AVRCP 延迟连接定时器。
 * 副作用：若定时器尚未初始化则创建并启动，重复调用不会重复创建。
 */
static void start_avrcp_connect(void)
{
    if (!rtos_is_oneshot_timer_init(&s_avrcp_tmr)) {
        rtos_init_oneshot_timer(&s_avrcp_tmr, AVRCP_CONNECT_DELAY_MS,
                                (timer_2handler_t)avrcp_connect_timer_cb, NULL, 0);
        rtos_start_oneshot_timer(&s_avrcp_tmr);
    }
}

/* ---------- 编码帧缓存管理 ---------- */

/*
 * 释放 SBC 编码帧节点缓存和堆内存。
 * 副作用：清空 s_nodes、释放 s_cache 并清零 s_frame_len；
 * 在切歌/停止/重新开始时调用，保证下次 START 干净分配。
 */
static void a2dp_cache_free(void)
{
    ring_buffer_node_clear(&s_nodes);
    ring_buffer_node_deinit(&s_nodes);
    if (s_cache) {
        os_free(s_cache);
        s_cache = NULL;
    }
    s_frame_len = 0;
}

/* ---------- 扬声器任务：SBC 解码 -> MAX98357 ---------- */

/*
 * 停止扬声器任务并等待其完全退出。
 * 副作用：置 s_started=0 唤醒任务，等待退出信号量后释放退出信号量和任务句柄；
 * 扬声器任务退出时会自行释放 I2S、解码器和编码帧缓存。
 */
static void speaker_stop_wait(void)
{
    if (!s_speaker)
        return;

    s_started = 0;
    if (s_speaker_sema)
        rtos_set_semaphore(&s_speaker_sema);

    if (s_speaker_exit_sema)
        rtos_get_semaphore(&s_speaker_exit_sema, BEKEN_WAIT_FOREVER);

    if (s_speaker_exit_sema) {
        rtos_deinit_semaphore(&s_speaker_exit_sema);
        s_speaker_exit_sema = NULL;
    }
    s_speaker = NULL;
}

/*
 * 创建扬声器解码/输出任务。
 * 返回值：kNoErr 成功，kInProgressErr 任务已存在，其他为创建失败错误码。
 * 副作用：创建 s_speaker 线程和退出同步信号量，调用前需已分配好 s_nodes/s_speaker_sema。
 */
static int speaker_task_init(void)
{
    bk_err_t ret;

    if (s_speaker)
        return kInProgressErr;

    // 退出信号量在创建线程前初始化，避免线程提前退出时 STOP 等待到不存在的信号量
    if (!s_speaker_exit_sema) {
        if (rtos_init_semaphore(&s_speaker_exit_sema, 1) != kNoErr) {
            LOGE("speaker exit sema init failed\n");
            return BK_FAIL;
        }
    }

    ret = rtos_create_thread(&s_speaker,
                             A2DP_SPEAKER_THREAD_PRI,
                             "a2dp_speaker",
                             (beken_thread_function_t)s_speaker_task,
                             A2DP_SPEAKER_THREAD_STACK_SIZE,
                             (beken_thread_arg_t)0);
    if (ret != kNoErr) {
        LOGE("speaker task create failed, ret=%d\n", ret);
        rtos_deinit_semaphore(&s_speaker_exit_sema);
        s_speaker_exit_sema = NULL;
        return ret;
    }

    return kNoErr;
}

/*
 * 扬声器任务：等待编码帧 -> SBC 解码 -> 写入 MAX98357 I2S。
 * arg：未使用。
 * 副作用：
 *   - 启动时按协商采样率打开 MAX98357，退出时关闭并释放解码器/缓存；
 *   - 写入 PCM 时若 TX 缓冲满会阻塞等待，属于正常背压；
 *   - 退出前释放 s_speaker_sema 并通知 s_speaker_exit_sema。
 */
static void s_speaker_task(void *arg)
{
    uint32_t rate = sbc_rate_to_hz(s_codec.cie.sbc_codec.sample_rate);  // I2S 输出采样率 Hz
    bk_err_t ret;

    LOGI("speaker start: rate=%uHz, channels=%u\n",
         (unsigned int)rate, (unsigned int)s_codec.cie.sbc_codec.channels);

    ret = max98357_open(rate);
    if (ret != BK_OK) {
        LOGE("max98357 open failed, ret=%d\n", ret);
        goto end;
    }
    max98357_set_volume(s_volume);

    if (!s_speaker_sema) {
        if (rtos_init_semaphore(&s_speaker_sema, 1) != kNoErr) {
            LOGE("speaker semaphore init failed\n");
            goto end;
        }
    }

    while (s_started) {
        uint32_t nodes;     // 当前缓存里待解码的 SBC 帧节点数

        // 等待 A2DP 数据回调投递编码帧；STOP 时也会被唤醒以检查退出条件
        rtos_get_semaphore(&s_speaker_sema, BEKEN_WAIT_FOREVER);
        if (!s_started)
            break;

        nodes = ring_buffer_node_get_fill_nodes(&s_nodes);
        while (nodes--) {
            uint8_t *inbuf = ring_buffer_node_peek_read_node(&s_nodes); // 指向节点头部长度字段
            uint16_t len;  // 本节点保存的 SBC 帧长度，单位字节

            if (!inbuf)
                break;

            // ring_buffer_node 每个节点前 2 字节保存帧长度（小端）
            len = (uint16_t)(inbuf[0] | (inbuf[1] << 8));
            inbuf += 2;     // 跳过长度头，指向真正的 SBC 帧数据

            ret = bk_sbc_decoder_frame_decode(&s_sbc, inbuf, len);
            ring_buffer_node_take_read_node(&s_nodes);
            if (ret < 0) {
                LOGE("sbc decode error: %d\n", ret);
                continue;
            }

            // 解码结果是 channel_number 声道交错的 16bit PCM，每声道 pcm_length 帧
            max98357_write_pcm((const int16_t *)s_sbc.pcm_sample,
                               s_sbc.pcm_length,
                               (uint8_t)s_sbc.channel_number);
        }
    }

end:
    // 停止并释放 I2S、解码器和缓存，保证 STOP 后重新 START 可以干净重建
    max98357_close();
    bk_sbc_decoder_deinit();
    if (s_speaker_sema) {
        rtos_deinit_semaphore(&s_speaker_sema);
        s_speaker_sema = NULL;
    }
    a2dp_cache_free();

    LOGI("speaker exit\n");
    // 通知 STOP 处理函数：本任务资源已全部释放，可以安全重建
    if (s_speaker_exit_sema)
        rtos_set_semaphore(&s_speaker_exit_sema);

    rtos_delete_thread(NULL);
}

/* ---------- 数据回调 ---------- */

/*
 * A2DP 数据回调（蓝牙协议栈上下文）。
 * data/data_len：一包编码数据，首字节低 4bit 为包含的 SBC 帧数。
 * 副作用：在堆上拷贝数据并投递 MSG_DATA；队列满或内存不足时丢弃该包。
 */
static void media_data_ind(const uint8_t *data, uint16_t data_len)
{
    a2dp_msg_t msg;     // 发往 A2DP 管理任务的消息
    int rc;

    os_memset(&msg, 0, sizeof(msg));
    if (!s_msg_q)
        return;

    // 拷贝一份编码数据到堆上交给管理任务，避免回调返回后原始缓冲失效
    msg.data = (char *)os_malloc(data_len);
    if (!msg.data) {
        LOGE("malloc %u bytes failed\n", (unsigned int)data_len);
        return;
    }

    os_memcpy(msg.data, data, data_len);
    msg.type = MSG_DATA;
    msg.len = data_len;

    rc = rtos_push_to_queue(&s_msg_q, &msg, BEKEN_NO_WAIT);
    if (rc != kNoErr) {
        LOGE("push data msg failed\n");
        if (msg.data)
            os_free(msg.data);
    }
}

/*
 * 通知 A2DP 管理任务暂停/停止音频流。
 * 副作用：向消息队列投递 MSG_STOP；队列满时仅打印错误。
 */
static void audio_suspend_ind(void)
{
    a2dp_msg_t msg;

    if (!s_msg_q)
        return;

    os_memset(&msg, 0, sizeof(msg));
    msg.type = MSG_STOP;
    if (rtos_push_to_queue(&s_msg_q, &msg, BEKEN_NO_WAIT) != kNoErr)
        LOGE("push stop msg failed\n");
}

/*
 * 通知 A2DP 管理任务开始音频流。
 * codec：当前 A2DP 协商好的 codec 信息，堆拷贝后放入消息。
 * 副作用：投递 MSG_START；队列满或内存不足时丢弃。
 */
static void audio_start_ind(const bk_a2dp_mcc_t *codec)
{
    a2dp_msg_t msg;
    int rc;

    if (!s_msg_q)
        return;

    os_memset(&msg, 0, sizeof(msg));
    msg.data = (char *)os_malloc(sizeof(bk_a2dp_mcc_t));
    if (!msg.data) {
        LOGE("malloc codec info failed\n");
        return;
    }

    os_memcpy(msg.data, codec, sizeof(bk_a2dp_mcc_t));
    msg.type = MSG_START;
    msg.len = sizeof(bk_a2dp_mcc_t);

    rc = rtos_push_to_queue(&s_msg_q, &msg, BEKEN_NO_WAIT);
    if (rc != kNoErr) {
        LOGE("push start msg failed\n");
        if (msg.data)
            os_free(msg.data);
    }
}

/* ---------- A2DP 管理任务 ---------- */

/*
 * A2DP 管理任务主循环。
 * arg：未使用。
 * 职责：
 *   1. 启动时根据配对记录决定自动回连还是等待新配对；
 *   2. 串行处理 MSG_START/MSG_DATA/MSG_STOP，避免蓝牙回调与解码任务并发操作；
 *   3. STOP 时等待扬声器任务完全退出，保证资源可以重新初始化。
 */
static void s_a2dp_main(void *arg)
{
    uint8_t recon_addr[6] = {0};    // 最近配对设备的蓝牙地址

    /*
     * 上电始终保持在可发现、可连接模式：
     *   - 新手机可以直接扫描并配对；
     *   - 已配对手机点击历史设备也能直接连接（link key 已在 Flash 中）；
     *   - 不主动进入不可被发现的静默回连模式，避免扫描不到设备、
     *     手机点击已配对设备也没有响应。
     */
    if (bluetooth_storage_get_newest_linkkey_info(recon_addr, NULL) < 0) {
        LOGI("no paired device, wait for phone pairing\n");
    } else {
        if (bluetooth_storage_find_volume_by_addr(recon_addr, &s_volume) < 0)
            s_volume = DEFAULT_A2DP_VOLUME;
        // 0 会静音，读到异常 0 时回退到默认 10% 音量
        if (s_volume == 0)
            s_volume = DEFAULT_A2DP_VOLUME;

        LOGI("saved device %02x:%02x:%02x:%02x:%02x:%02x, vol=%u, wait for phone connect\n",
             recon_addr[5], recon_addr[4], recon_addr[3],
             recon_addr[2], recon_addr[1], recon_addr[0],
             (unsigned int)s_volume);
    }
    bt_manager_set_mode(BT_MNG_MODE_PAIRING);

    while (1) {
        a2dp_msg_t msg;     // 从队列取出的消息
        bk_err_t err = rtos_pop_from_queue(&s_msg_q, &msg, BEKEN_WAIT_FOREVER);

        if (err != kNoErr)
            continue;

        switch (msg.type) {
        case MSG_START: {
            bk_a2dp_mcc_t *codec = (bk_a2dp_mcc_t *)msg.data;   // 协商好的 codec 参数

            LOGI("codec start: type=%u\n", (unsigned int)codec->type);
            if (codec->type != CODEC_AUDIO_SBC) {
                LOGE("unsupported a2dp codec %u, only SBC supported\n",
                     (unsigned int)codec->type);
                os_free(msg.data);
                break;
            }

            // 切歌/切换播放软件时可能在没有 STOP 的情况下再次收到 START，
            // 必须先等旧扬声器任务退出，避免并发释放它正在使用的缓存
            speaker_stop_wait();
            if (s_cache)
                a2dp_cache_free();

            s_codec = *codec;
            s_frame_len = sbc_frame_length(codec);
            LOGI("sbc: rate=%uHz ch=%u mode=%u sub=%u block=%u bitpool=%u frame_len=%u\n",
                 (unsigned int)s_codec.cie.sbc_codec.sample_rate,
                 (unsigned int)s_codec.cie.sbc_codec.channels,
                 (unsigned int)s_codec.cie.sbc_codec.channel_mode,
                 (unsigned int)s_codec.cie.sbc_codec.subbands,
                 (unsigned int)s_codec.cie.sbc_codec.block_len,
                 (unsigned int)s_codec.cie.sbc_codec.bit_pool,
                 (unsigned int)s_frame_len);

            bk_sbc_decoder_init(&s_sbc);

            // 每个节点 = 2 字节长度头 + 1 帧 SBC 编码数据
            s_cache = (uint8_t *)os_malloc((s_frame_len + 2) * A2DP_SBC_MAX_FRAME_NUMS);
            if (!s_cache) {
                LOGE("malloc sbc cache failed\n");
                os_free(msg.data);
                break;
            }
            ring_buffer_node_init(&s_nodes, s_cache,
                                  s_frame_len + 2, A2DP_SBC_MAX_FRAME_NUMS);

            s_started = 1;
            s_drop_logged = 0;
            if (speaker_task_init() != kNoErr) {
                LOGE("speaker task init failed\n");
                s_started = 0;
                a2dp_cache_free();
            }
            os_free(msg.data);
        }
        break;

        case MSG_DATA: {
            uint8_t *fb = (uint8_t *)msg.data;  // 指向这包编码数据首字节

            if (s_started && s_codec.type == CODEC_AUDIO_SBC && msg.len > 1) {
                uint8_t frame_num = fb[0] & 0xF;    // A2DP 包头低 4bit 表示本包 SBC 帧数
                uint16_t payload_len = msg.len - 1; // 去掉 1 字节包头后的有效载荷长度

                fb++;
                if (frame_num == 0) {
                    LOGE("invalid sbc frame num 0\n");
                } else {
                    // 同一包内每个 SBC 帧等长，直接按帧数均分载荷长度
                    uint16_t tmp_len = payload_len / frame_num;

                    for (uint8_t i = 0; i < frame_num; i++) {
                        if (ring_buffer_node_get_free_nodes(&s_nodes)) {
                            ring_buffer_node_write(&s_nodes, fb, tmp_len);
                            fb += tmp_len;
                        } else {
                            // 缓存满时丢弃剩余编码帧，避免阻塞蓝牙回调；
                            // 只在首次发生时打印，防止高频串口日志进一步拖慢解码任务
                            if (!s_drop_logged) {
                                s_drop_logged = 1;
                                LOGW("a2dp cache full, drop incoming frames\n");
                            }
                            break;
                        }
                    }
                    if (s_speaker_sema)
                        rtos_set_semaphore(&s_speaker_sema);
                }
            }
            os_free(msg.data);
        }
        break;

        case MSG_STOP: {
            LOGI("audio stop\n");
            if (s_speaker) {
                // 等待扬声器任务完成 I2S/解码器/缓存清理；线程已提前退出则信号量已置位
                speaker_stop_wait();
            } else if (s_cache) {
                // 任务创建失败时没有扬声器任务负责释放缓存，这里兜底释放
                a2dp_cache_free();
            }
        }
        break;

        default:
            break;
        }
    }
}

/*
 * 创建 A2DP 消息队列和管理任务。
 * 返回值：kNoErr 成功，kInProgressErr 已初始化，其他为创建失败错误码。
 * 副作用：分配 s_msg_q 并创建 s_task；线程创建失败时回滚队列。
 */
static int a2dp_task_init(void)
{
    bk_err_t ret;

    if (s_task || s_msg_q)
        return kInProgressErr;

    ret = rtos_init_queue(&s_msg_q, "a2dp_msg_q",
                          sizeof(a2dp_msg_t), BT_AUDIO_SINK_DEMO_MSG_COUNT);
    if (ret != kNoErr) {
        LOGE("msg queue init failed\n");
        return ret;
    }

    ret = rtos_create_thread(&s_task,
                             A2DP_SINK_DEMO_TASK_PRIORITY,
                             "a2dp_main",
                             (beken_thread_function_t)s_a2dp_main,
                             A2DP_SINK_DEMO_TASK_STACK_SIZE,
                             (beken_thread_arg_t)0);
    if (ret != kNoErr) {
        LOGE("a2dp task create failed\n");
        rtos_deinit_queue(&s_msg_q);
        s_msg_q = NULL;
        return ret;
    }

    return kNoErr;
}

/* ---------- 蓝牙回调 ---------- */

/*
 * A2DP 协议栈回调（蓝牙协议栈上下文）。
 * event：A2DP 事件类型；p_param：事件参数联合体。
 * 职责：把连接/播放状态转换为本模块的启动、停止动作，不在此上下文做耗时解码。
 */
static void a2dp_sink_cb(bk_a2dp_cb_event_t event, bk_a2dp_cb_param_t *p_param)
{
    LOGD("a2dp event: %d\n", event);

    switch (event) {
    case BK_A2DP_PROF_STATE_EVT:
        LOGI("a2dp init action=%d status=%d reason=%d\n",
             p_param->a2dp_prof_stat.action,
             p_param->a2dp_prof_stat.status,
             p_param->a2dp_prof_stat.reason);
        if (!p_param->a2dp_prof_stat.status && s_bt_init_sema)
            rtos_set_semaphore(&s_bt_init_sema);
        break;

    case BK_A2DP_CONNECTION_STATE_EVT: {
        uint8_t *bda = p_param->conn_state.remote_bda;

        LOGI("a2dp conn state=%d [%02x:%02x:%02x:%02x:%02x:%02x]\n",
             p_param->conn_state.state,
             bda[5], bda[4], bda[3], bda[2], bda[1], bda[0]);

        if (p_param->conn_state.state == BK_A2DP_CONNECTION_STATE_DISCONNECTED) {
            s_a2dp_state = 0;
            if (s_audio_state == BK_A2DP_AUDIO_STATE_STARTED) {
                s_audio_state = BK_A2DP_AUDIO_STATE_SUSPEND;
                audio_suspend_ind();
            }
        } else if (p_param->conn_state.state == BK_A2DP_CONNECTION_STATE_CONNECTED) {
            bt_manager_set_connect_state(BT_STATE_PROFILE_CONNECTED);
            s_a2dp_state = 1;
            if (!s_avrcp_state)
                start_avrcp_connect();
        }
    }
    break;

    case BK_A2DP_AUDIO_STATE_EVT:
        LOGI("a2dp audio state=%d\n", p_param->audio_state.state);
        if (p_param->audio_state.state == BK_A2DP_AUDIO_STATE_STARTED) {
            s_audio_state = p_param->audio_state.state;
            audio_start_ind(&s_codec);
        } else if (p_param->audio_state.state == BK_A2DP_AUDIO_STATE_SUSPEND
                   && s_audio_state == BK_A2DP_AUDIO_STATE_STARTED) {
            s_audio_state = p_param->audio_state.state;
            audio_suspend_ind();
        }
        break;

    case BK_A2DP_AUDIO_CFG_EVT:
        s_codec = p_param->audio_cfg.mcc;
        LOGI("a2dp codec cfg: type=%u\n", (unsigned int)s_codec.type);
        break;

    default:
        break;
    }
}

/*
 * GAP 事件回调：新手机配对时写回默认音量。
 * event：GAP 事件；param：事件参数，link_key_notif 里带手机地址。
 * 副作用：更新 s_volume 并写 Flash，保证新设备首次播放音量为 10%。
 */
static void gap_event_cb(bk_gap_bt_cb_event_t event, bk_bt_gap_cb_param_t *param)
{
    // 首次配对保存 link key 后写入默认音量，后续手机可回连并恢复音量
    if (event == BK_BT_GAP_LINK_KEY_NOTIF_EVT) {
        s_volume = DEFAULT_A2DP_VOLUME;
        bluetooth_storage_save_volume(param->link_key_notif.bda, s_volume);
    }
}

/*
 * 判断 AVRCP CT 是否处于可发送命令的连接状态。
 * 返回值：1 可发送，0 已断开或地址无效。
 */
static uint8_t avrcp_ct_ready(void)
{
    if (!s_a2dp_state || !s_avrcp_state)
        return 0;

    for (int i = 0; i < 6; i++) {
        if (s_remote_bda[i])
            return 1;
    }
    return 0;
}

/*
 * AVRCP Controller 回调（本机作为控制端连接手机）。
 * event/param：AVRCP CT 事件及参数。
 * 职责：连接后查询并注册播放状态/曲目变化通知；实际播放控制由手机发起。
 */
static void avrcp_ct_cb(bk_avrcp_ct_cb_event_t event, bk_avrcp_ct_cb_param_t *param)
{
    switch (event) {
    case BK_AVRCP_CT_CONNECTION_STATE_EVT: {
        uint8_t *bda = param->conn_state.remote_bda;

        LOGI("avrcp ct conn=%d [%02x:%02x:%02x:%02x:%02x:%02x]\n",
             param->conn_state.connected,
             bda[5], bda[4], bda[3], bda[2], bda[1], bda[0]);
        s_avrcp_state = param->conn_state.connected;
        if (param->conn_state.connected) {
            os_memcpy(s_remote_bda, bda, 6);
            bk_bt_avrcp_ct_send_get_rn_capabilities_cmd(bda);
        } else {
            os_memset(s_remote_bda, 0, sizeof(s_remote_bda));
        }
    }
    break;

    case BK_AVRCP_CT_GET_RN_CAPABILITIES_RSP_EVT:
        // 已断开时不再发通知注册命令，避免 ACL 已断后继续写 L2CAP
        if (!avrcp_ct_ready())
            break;
        // 手机支持播放状态/曲目变化通知时注册，便于后续状态同步
        if (param->get_rn_caps_rsp.evt_set.bits & (0x01 << BK_AVRCP_RN_PLAY_STATUS_CHANGE))
            bk_bt_avrcp_ct_send_register_notification_cmd(s_remote_bda,
                                                          BK_AVRCP_RN_PLAY_STATUS_CHANGE, 0);
        if (param->get_rn_caps_rsp.evt_set.bits & (0x01 << BK_AVRCP_RN_TRACK_CHANGE))
            bk_bt_avrcp_ct_send_register_notification_cmd(s_remote_bda,
                                                          BK_AVRCP_RN_TRACK_CHANGE, 0);
        break;

    case BK_AVRCP_CT_PASSTHROUGH_RSP_EVT:
        if (s_avrcp_sema
            && param->psth_rsp.key_state == BK_AVRCP_PT_CMD_STATE_PRESSED
            && (param->psth_rsp.key_code == BK_AVRCP_PT_CMD_PLAY
                || param->psth_rsp.key_code == BK_AVRCP_PT_CMD_PAUSE
                || param->psth_rsp.key_code == BK_AVRCP_PT_CMD_FORWARD
                || param->psth_rsp.key_code == BK_AVRCP_PT_CMD_BACKWARD)) {
            rtos_set_semaphore(&s_avrcp_sema);
        }
        break;

    case BK_AVRCP_CT_CHANGE_NOTIFY_EVT:
        // 已断开时不重新注册，避免切换 App 断开瞬间触发 L2CAP 写失败日志
        if (!avrcp_ct_ready())
            break;
        // 通知完成后需要重新注册，否则只能收到一次事件
        if (param->change_ntf.event_id == BK_AVRCP_RN_PLAY_STATUS_CHANGE)
            bk_bt_avrcp_ct_send_register_notification_cmd(s_remote_bda,
                                                          BK_AVRCP_RN_PLAY_STATUS_CHANGE, 0);
        else if (param->change_ntf.event_id == BK_AVRCP_RN_TRACK_CHANGE)
            bk_bt_avrcp_ct_send_register_notification_cmd(s_remote_bda,
                                                          BK_AVRCP_RN_TRACK_CHANGE, 0);
        break;

    default:
        break;
    }
}

/*
 * AVRCP Target 回调（本机作为被控端接收手机的音量/通知命令）。
 * event/param：AVRCP TG 事件及参数。
 * 副作用：
 *   - 收到绝对音量命令时更新 s_volume、MAX98357 数字音量并保存 Flash；
 *   - 手机注册音量变化通知时，立即返回当前音量的 INTERIM 响应。
 */
static void avrcp_tg_cb(bk_avrcp_tg_cb_event_t event, bk_avrcp_tg_cb_param_t *param)
{
    switch (event) {
    case BK_AVRCP_TG_CONNECTION_STATE_EVT:
        LOGI("avrcp tg conn=%d\n", param->conn_stat.connected);
        // 断开时清空通知位图，重连后重新由手机注册
        if (!param->conn_stat.connected)
            s_tg_noti = 0;
        break;

    case BK_AVRCP_TG_SET_ABSOLUTE_VOLUME_CMD_EVT: {
        uint8_t vol = param->set_abs_vol.volume;    // 手机要求的 0~127 音量

        if (vol > MAX98357_VOLUME_MAX)
            vol = MAX98357_VOLUME_MAX;

        s_volume = vol;
        max98357_set_volume(s_volume);
        LOGI("absolute volume=%u\n", (unsigned int)s_volume);

        // 保存到当前连接手机，下次回连恢复音量
        bluetooth_storage_save_volume(bt_manager_get_connected_device(), s_volume);
    }
    break;

    case BK_AVRCP_TG_REGISTER_NOTIFICATION_EVT: {
        bk_avrcp_rn_param_t cmd;    // 通知响应参数
        uint8_t bda[6];             // 发起注册的手机地址

        os_memset(&cmd, 0, sizeof(cmd));
        s_tg_noti |= (1 << param->reg_ntf.event_id);

        if (param->reg_ntf.event_id == BK_AVRCP_RN_VOLUME_CHANGE) {
            os_memcpy(bda, param->reg_ntf.remote_bda, 6);
            cmd.volume = s_volume;
            if (bk_bt_avrcp_tg_send_rn_rsp(bda, BK_AVRCP_RN_VOLUME_CHANGE,
                                           BK_AVRCP_RN_RSP_INTERIM, &cmd))
                LOGE("send volume notification response failed\n");
        }
    }
    break;

    default:
        break;
    }
}

/* ---------- 对外接口 ---------- */

/*
 * 获取当前蓝牙音乐音量。
 * 返回值：0~127 的音量值。
 */
uint8_t a2dp_sink_get_volume(void)
{
    return s_volume;
}

/*
 * 设置蓝牙音乐音量。
 * volume：0~127，超过 127 自动截断到最大。
 * 副作用：更新全局音量、MAX98357 数字音量并保存到当前配对手机记录。
 */
void a2dp_sink_set_volume(uint8_t volume)
{
    if (volume > MAX98357_VOLUME_MAX)
        volume = MAX98357_VOLUME_MAX;

    s_volume = volume;
    max98357_set_volume(s_volume);
    bluetooth_storage_save_volume(bt_manager_get_connected_device(), s_volume);
}

/*
 * 初始化 A2DP Sink 全流程。
 * 返回值：0 成功，负数失败。
 * 副作用：
 *   - 注册 GAP/A2DP/AVRCP 回调并创建管理任务；
 *   - 初始化 A2DP/AVRCP 协议栈，等待 A2DP profile ready 后注册数据回调；
 *   - 失败路径不启动播放，调用方应检查返回值。
 */
int a2dp_sink_init(void)
{
    // 只关心新配对事件，其余连接状态由 A2DP 回调处理
    btm_callback_s btm_cb = {
        .gap_cb = gap_event_cb,
        .start_connect_cb = a2dp_connect_cb,
        .stop_connect_cb = a2dp_stop_connect_cb,
        .start_disconnect_cb = a2dp_disconnect_cb,
    };
    bk_avrcp_rn_evt_cap_mask_t tmp_cap = {0};       // 协议栈支持的通知能力
    bk_avrcp_rn_evt_cap_mask_t final_cap = {
        .bits = (1 << BK_AVRCP_RN_VOLUME_CHANGE),   // 本工程只需要音量变化通知
    };
    int ret;

    LOGI("a2dp sink init\n");

    // 两个信号量：一个等 profile ready，一个预留给未来本机控制命令同步
    if (rtos_init_semaphore(&s_bt_init_sema, 1) != kNoErr)
        return -1;
    if (rtos_init_semaphore(&s_avrcp_sema, 1) != kNoErr)
        return -1;

    bt_manager_register_callback(&btm_cb);
    if (a2dp_task_init() != kNoErr)
        return -1;

    bk_bt_avrcp_ct_init();
    bk_bt_avrcp_ct_register_callback(avrcp_ct_cb);

    bk_bt_avrcp_tg_init();
    bk_bt_avrcp_tg_get_rn_evt_cap(BK_AVRCP_RN_CAP_API_METHOD_ALLOWED, &tmp_cap);
    final_cap.bits &= tmp_cap.bits;                 // 取交集，避免设置不支持的通知
    LOGI("avrcp rn cap=0x%x\n", (unsigned int)final_cap.bits);
    if (bk_bt_avrcp_tg_set_rn_evt_cap(&final_cap)) {
        LOGE("avrcp set rn cap failed\n");
        return -1;
    }
    bk_bt_avrcp_tg_register_callback(avrcp_tg_cb);

    ret = bk_bt_a2dp_register_callback(a2dp_sink_cb);
    if (ret) {
        LOGE("a2dp register callback failed, ret=%d\n", ret);
        return -1;
    }

    ret = bk_bt_a2dp_sink_init(0);              // 仅支持 SBC，不支持 AAC
    if (ret) {
        LOGE("a2dp sink init failed, ret=%d\n", ret);
        return -1;
    }

    // 等待 A2DP profile 初始化完成再注册数据回调，否则协议栈可能拒绝
    if (rtos_get_semaphore(&s_bt_init_sema, 6 * 1000) != BK_OK) {
        LOGE("wait a2dp profile init timeout\n");
        return -1;
    }

    ret = bk_bt_a2dp_sink_register_data_callback(media_data_ind);
    if (ret) {
        LOGE("a2dp register data callback failed, ret=%d\n", ret);
        return -1;
    }

    LOGI("a2dp sink init ok\n");
    return 0;
}
