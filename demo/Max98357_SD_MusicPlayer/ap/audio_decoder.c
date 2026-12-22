/*
 * 音乐播放控制模块
 *
 * 基于 Armino bk_audio_player：
 *   - 文件读取：SDK 自带 file source（FatFs + VFS）
 *   - 解码：复用 SDK 各格式 decoder 插件，不重写解码器
 *   - 输出：注册本工程的 max98357 sink（I2S）
 *
 * 播放流程：
 *   上电扫描 /sd0 根目录 -> 按文件名排序 -> 加入播放列表 -> 默认选中第一首但不自动播放；
 *   按下 P14 后才开始播放选中曲目；播放模式为顺序循环，一首播完自动切下一首。
 *   未开始播放时按 P17/P16 只移动选中项，不启动出声。
 *
 * 注意：播放器事件回调运行在播放器内部任务上下文，回调里只更新状态和打印日志，
 * 不在回调里调用会阻塞等待的播放器 API，避免死锁。
 */

#include "audio_decoder.h"
#include "max98357.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <os/os.h>
#include <components/log.h>
#include <components/bk_audio_player/bk_audio_player.h>
#include <components/bk_audio_player/plugins/sources/bk_audio_player_file_source.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_mp3_decoder.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_wav_decoder.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_aac_decoder.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_m4a_decoder.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_amr_decoder.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_flac_decoder.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_ogg_decoder.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_opus_decoder.h>
#include <components/bk_audio_player/plugins/decoders/bk_audio_player_ts_decoder.h>

#include "bk_posix.h"

#define TAG "MUSIC"

// 默认从 TF 卡根目录扫描，最多保存 64 首
static const char root_dir[] = "/sd0";
// 默认音量 10%，范围 0~100，核心层会换算成 0~63 交给 sink
static const int default_volume = 6;

typedef struct {
    char path[288];     // 完整路径，例如 /sd0/test.mp3，留足 FAT 长文件名长度
    char name[256];     // 文件名，串口显示用，最大支持 FF_MAX_LFN(255) 字节
} song_t;

static bk_audio_player_handle_t s_player;   // 播放器句柄，初始化后非空
static song_t s_songs[64];                  // 播放列表，按文件名排序，最多 64 首
static int s_count;                         // 扫描到的曲目总数，0 表示没有可播放文件
static int s_index;                         // 当前选中曲目索引，范围 0 ~ s_count-1
static bool s_started;                      // 是否已经开始过播放，false=上电仅选中未出声
static bool s_paused;                       // 当前是否处于暂停状态，由事件回调维护
static bool s_need_replay;                  // 暂停时切歌已停止 pipeline，继续播放需从头播放当前选中曲目

/* ---------- 文件扫描 ---------- */

/*
 * 判断文件名扩展名是否为支持的音频格式（不区分大小写）。
 * name：文件名，例如 "test.MP3"。
 * 返回 true 支持，false 不支持。
 */
static bool ext_supported(const char *name)
{
    static const char *exts[] = {
        ".mp3", ".wav", ".aac", ".m4a", ".amr",
        ".flac", ".ogg", ".opus", ".ts",
    };

    const char *ext = strrchr(name, '.');
    if (!ext)
        return false;

    for (int i = 0; i < (int)(sizeof(exts) / sizeof(exts[0])); i++) {
        if (strcasecmp(ext, exts[i]) == 0)
            return true;
    }

    return false;
}

// qsort 比较函数：按文件名升序，保证每次上电播放顺序一致
static int song_cmp(const void *a, const void *b)
{
    return strcmp(((const song_t *)a)->name, ((const song_t *)b)->name);
}

/*
 * 扫描 /sd0 根目录，收集支持的音频文件并排序。
 * 无参数；返回收集到的曲目数，0 表示目录打不开或没有支持的文件。
 * 副作用：清空并重填 s_songs/s_count，只扫描根目录不递归子目录。
 */
static int scan_root(void)
{
    DIR *dir = opendir(root_dir);
    struct dirent *entry;

    if (!dir) {
        BK_LOGE(TAG, "open dir %s failed\n", root_dir);
        return 0;
    }

    s_count = 0;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        // 只处理根目录文件，跳过子目录
        if (entry->d_type == DT_DIR)
            continue;
        if (!ext_supported(entry->d_name))
            continue;
        // 列表满了就停止收集，避免数组越界；已收集的曲目仍可正常播放
        if (s_count >= (int)(sizeof(s_songs) / sizeof(s_songs[0]))) {
            BK_LOGW(TAG, "too many songs, stop at %d\n", (int)(sizeof(s_songs) / sizeof(s_songs[0])));
            break;
        }

        snprintf(s_songs[s_count].path, sizeof(s_songs[s_count].path),
                 "%s/%s", root_dir, entry->d_name);
        snprintf(s_songs[s_count].name, sizeof(s_songs[s_count].name),
                 "%s", entry->d_name);
        s_count++;
    }
    closedir(dir);

    // 按文件名排序，用户按 01.mp3、02.mp3 命名即可固定播放顺序
    qsort(s_songs, s_count, sizeof(s_songs[0]), song_cmp);
    return s_count;
}

/* ---------- 播放器事件 ---------- */

/*
 * 播放器事件回调，运行在播放器内部任务上下文。
 * event：事件类型；extra/args：SDK 附加参数，本工程不使用。
 * 无返回值；只更新本地索引/暂停状态并打印日志，不调用阻塞型播放器 API。
 */
static void player_event(audio_player_event_type_t event, void *extra, void *args)
{
    (void)extra;
    (void)args;

    switch (event) {
    case AUDIO_PLAYER_EVENT_SONG_START:
        // 新歌 pipeline 已建立，标记已进入播放状态并清掉暂停标志
        s_started = true;
        s_paused = false;
        if (s_count > 0)
            BK_LOGI(TAG, "playing [%d/%d] %s\n", s_index + 1, s_count, s_songs[s_index].name);
        break;

    case AUDIO_PLAYER_EVENT_SONG_FINISH:
        // 顺序循环模式下，SDK 处理完本事件后会自动切到下一首，
        // 这里先同步本地索引，保证随后的 SONG_START 打印的是新曲目
        if (s_count > 0) {
            BK_LOGI(TAG, "finish [%d/%d] %s\n", s_index + 1, s_count, s_songs[s_index].name);
            s_index = (s_index + 1) % s_count;
        }
        break;

    case AUDIO_PLAYER_EVENT_SONG_FAILURE:
        if (s_count > 0) {
            BK_LOGE(TAG, "play [%d/%d] %s failed\n", s_index + 1, s_count, s_songs[s_index].name);
            // 失败后 SDK 同样会自动尝试下一首，本地索引按同样规则前进
            s_index = (s_index + 1) % s_count;
        }
        break;

    case AUDIO_PLAYER_EVENT_SONG_PAUSE:
        s_paused = true;
        BK_LOGI(TAG, "paused\n");
        break;

    case AUDIO_PLAYER_EVENT_SONG_RESUME:
        s_paused = false;
        BK_LOGI(TAG, "resumed\n");
        break;

    default:
        break;
    }
}

/* ---------- 插件注册 ---------- */

/*
 * 注册 file source、MAX98357 sink 和所有支持的解码器。
 * 无参数；返回 BK_OK 成功，失败返回 BK_FAIL。
 * 失败时由调用方 audio_player_init() 删除播放器完成回滚。
 */
static bk_err_t register_plugins(void)
{
    const bk_audio_player_decoder_ops_t *decoders[] = {
        bk_audio_player_get_mp3_decoder_ops(),
        bk_audio_player_get_wav_decoder_ops(),
        bk_audio_player_get_aac_decoder_ops(),
        bk_audio_player_get_m4a_decoder_ops(),
        bk_audio_player_get_amr_decoder_ops(),
        bk_audio_player_get_flac_decoder_ops(),
        bk_audio_player_get_ogg_decoder_ops(),
        bk_audio_player_get_opus_decoder_ops(),
        bk_audio_player_get_ts_decoder_ops(),
    };
    int ret;

    // 文件 source 直接读 /sd0 下的音频文件
    ret = bk_audio_player_register_source(s_player, bk_audio_player_get_file_source_ops());
    if (ret != AUDIO_PLAYER_OK) {
        BK_LOGE(TAG, "register file source failed, ret=%d\n", ret);
        return BK_FAIL;
    }

    // 输出使用 MAX98357 I2S sink
    ret = bk_audio_player_register_sink(s_player, max98357_get_sink_ops());
    if (ret != AUDIO_PLAYER_OK) {
        BK_LOGE(TAG, "register max98357 sink failed, ret=%d\n", ret);
        return BK_FAIL;
    }

    // 每个 decoder 插件负责某种格式，全部注册后由 file source 按扩展名自动选择
    for (int i = 0; i < (int)(sizeof(decoders) / sizeof(decoders[0])); i++) {
        if (!decoders[i])
            continue;
        ret = bk_audio_player_register_decoder(s_player, decoders[i]);
        if (ret != AUDIO_PLAYER_OK) {
            BK_LOGE(TAG, "register decoder %d failed, ret=%d\n", i, ret);
            return BK_FAIL;
        }
    }

    return BK_OK;
}

/* ---------- 对外接口 ---------- */

bk_err_t audio_player_init(void)
{
    bk_audio_player_cfg_t cfg = DEFAULT_AUDIO_PLAYER_CONFIG();
    int ret;

    // 重复调用直接返回，防止创建多个播放器实例
    if (s_player)
        return BK_OK;

    s_started = false;
    s_paused = false;
    s_need_replay = false;
    cfg.event_handler = player_event;   // 播放事件回调，只记录状态和日志
    cfg.args = NULL;

    ret = bk_audio_player_new(&s_player, &cfg);
    if (ret != AUDIO_PLAYER_OK) {
        BK_LOGE(TAG, "create player failed, ret=%d\n", ret);
        s_player = NULL;
        return BK_FAIL;
    }

    if (register_plugins() != BK_OK) {
        // 注册失败回滚已创建的播放器，避免留下半初始化对象
        bk_audio_player_delete(s_player);
        s_player = NULL;
        return BK_FAIL;
    }

    // 顺序循环：播完一首自动下一首，首尾循环
    bk_audio_player_set_play_mode(s_player, AUDIO_PLAYER_MODE_SEQUENCE_LOOP);
    BK_LOGI(TAG, "audio player init ok\n");
    return BK_OK;
}

bk_err_t audio_player_scan(void)
{
    int ret;

    if (!s_player) {
        BK_LOGE(TAG, "player not init\n");
        return BK_FAIL;
    }

    // 重新扫描前先清空 SDK 播放列表和本地状态，保证列表一致；
    // 扫描只负责选歌，不调用 bk_audio_player_start()，因此上电不会自动出声
    bk_audio_player_clear_music_list(s_player);
    s_index = 0;
    s_started = false;
    s_paused = false;
    s_need_replay = false;

    BK_LOGI(TAG, "scan %s ...\n", root_dir);
    if (scan_root() <= 0) {
        BK_LOGW(TAG, "no supported audio file in %s\n", root_dir);
        return BK_FAIL;
    }

    BK_LOGI(TAG, "found %d audio file(s):\n", s_count);
    for (int i = 0; i < s_count; i++) {
        BK_LOGI(TAG, "  [%d] %s\n", i + 1, s_songs[i].name);
        ret = bk_audio_player_add_music(s_player, s_songs[i].name, s_songs[i].path);
        if (ret != AUDIO_PLAYER_OK) {
            BK_LOGE(TAG, "add music %s failed, ret=%d\n", s_songs[i].name, ret);
            // 添加失败时播放列表不完整，下次调用 audio_player_scan() 会先清空再重扫
            return BK_FAIL;
        }
    }

    // 默认选中第一首，等待用户按 P14 再开始播放
    s_index = 0;
    BK_LOGI(TAG, "selected [1/%d] %s, press P14 to play\n", s_count, s_songs[0].name);
    return BK_OK;
}

/*
 * 暂停状态下切换曲目：SDK 的 prev/next 会直接开始播放新曲目，不符合暂停语义。
 * 这里只停掉当前 pipeline 并保留暂停标志，等按 P14 时再从选中曲目开头播放。
 */
static void pause_track_switched(void)
{
    int ret = bk_audio_player_stop(s_player);

    if (ret != AUDIO_PLAYER_OK)
        BK_LOGE(TAG, "stop failed, ret=%d\n", ret);
    s_need_replay = true;
    BK_LOGI(TAG, "paused, selected [%d/%d] %s\n", s_index + 1, s_count, s_songs[s_index].name);
}

void audio_player_prev(void)
{
    int old;
    int ret;

    if (!s_player || s_count <= 0)
        return;

    // 上电后还没开始播放：只移动选中项并打印，不调用 SDK 的 prev()，
    // 因为 SDK 的 prev() 会立即开始播放切到的曲目
    old = s_index;
    s_index = (s_index - 1 + s_count) % s_count;
    if (!s_started) {
        BK_LOGI(TAG, "selected [%d/%d] %s, press P14 to play\n",
                s_index + 1, s_count, s_songs[s_index].name);
        return;
    }

    // 暂停中切歌：保持暂停，不自动出声；只有播放中切歌才自动播放
    if (s_paused) {
        if (s_index != old)
            pause_track_switched();
        return;
    }

    // SDK 的 prev() 会在内部先更新核心层索引，再在任务中触发 SONG_START 事件；
    // 因此这里必须先同步本地索引，保证事件回调打印的是目标曲目
    ret = bk_audio_player_prev(s_player);
    if (ret != AUDIO_PLAYER_OK)
        BK_LOGE(TAG, "prev failed, ret=%d\n", ret);
}

void audio_player_next(void)
{
    int old;
    int ret;

    if (!s_player || s_count <= 0)
        return;

    // 未开始播放时同 prev()：只移动选中项，不自动播放
    old = s_index;
    s_index = (s_index + 1) % s_count;
    if (!s_started) {
        BK_LOGI(TAG, "selected [%d/%d] %s, press P14 to play\n",
                s_index + 1, s_count, s_songs[s_index].name);
        return;
    }

    if (s_paused) {
        if (s_index != old)
            pause_track_switched();
        return;
    }

    // 播放中：先同步本地索引，SDK 内部会同步推进核心层曲目索引并开始播放
    ret = bk_audio_player_next(s_player);
    if (ret != AUDIO_PLAYER_OK)
        BK_LOGE(TAG, "next failed, ret=%d\n", ret);
}

void audio_player_toggle_pause(void)
{
    bool was_paused = s_paused;
    int ret;

    if (!s_player)
        return;

    // 上电默认只选中第一首不播放；第一次按 P14 时从当前选中曲目开始播放。
    // 这里用 jumpto(选中索引)，既能播放第一首，也能播放未播放时用 P17/P16 选中的曲目
    if (!s_started) {
        if (s_count <= 0)
            return;

        ret = bk_audio_player_jumpto(s_player, s_index);
        if (ret != AUDIO_PLAYER_OK) {
            BK_LOGE(TAG, "play index %d failed, ret=%d\n", s_index, ret);
            return;
        }

        // 必须在播放启动返回后设置音量：此时 sink 已打开，
        // 核心层 set_volume 会访问已打开的 sink，过早调用会因 sink 为空出错
        bk_audio_player_set_volume(s_player, default_volume);
        BK_LOGI(TAG, "volume set to %d%%\n", default_volume);
        return;
    }

    // 暂停中切过歌：旧 pipeline 已停止，继续时从当前选中曲目开头播放
    if (was_paused && s_need_replay) {
        ret = bk_audio_player_jumpto(s_player, s_index);
        if (ret == AUDIO_PLAYER_OK)
            s_need_replay = false;
        else
            BK_LOGE(TAG, "play index %d failed, ret=%d\n", s_index, ret);
        return;
    }

    // 已开始播放：暂停状态按 P14 继续，播放中按 P14 暂停；状态由事件回调同步维护
    if (was_paused)
        ret = bk_audio_player_resume(s_player);
    else
        ret = bk_audio_player_pause(s_player);

    if (ret != AUDIO_PLAYER_OK)
        BK_LOGE(TAG, "%s failed, ret=%d\n", was_paused ? "resume" : "pause", ret);
}

int audio_player_count(void)
{
    return s_count;
}
