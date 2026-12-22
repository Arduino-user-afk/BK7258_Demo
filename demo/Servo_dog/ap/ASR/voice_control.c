/*
 * 语音控制任务：
 *   1. 连接局域网 WiFi STA，保留 bk7258_web SoftAP 供网页控制；
 *   2. 初始化麦克风，VAD 检测整句并流式上传 FunASR；
 *   3. 识别文本经 text_match 匹配词条，命中后调用 dog_ctrl_set_action() 执行动作。
 *
 * 任务固定到 CPU1，避免音频/网络处理占用 CPU0 的软件 PWM 中断。
 */
#include "voice_control.h"

#include <components/log.h>
#include <os/os.h>
#include <string.h>

#include "asr_net.h"
#include "mic.h"
#include "vad.h"
#include "text_match.h"
#include "dog_ctrl.h"

#define TAG "VOICE"

enum {
    TEXT_MAX_LEN = 160,     // ASR 文本最大长度，字节
    VOICE_TASK_STACK = 6144,
};

static void voice_task(void *arg)
{
    char text[TEXT_MAX_LEN];
    char out[128];
    uint8_t action = 0;
    const char *word = NULL;

    (void)arg;

    while (asr_net_wifi_connect(VOICE_WIFI_SSID, VOICE_WIFI_PASSWORD) != BK_OK) {
        BK_LOGE(TAG, "wifi connect failed, retry...\r\n");
        rtos_delay_milliseconds(3000);
    }
    BK_LOGI(TAG, "wifi ready, asr server=%s:%u\r\n",
            VOICE_ASR_SERVER_IP, (unsigned int)VOICE_ASR_SERVER_PORT);

    while (mic_init(VOICE_MIC_SELECT) != BK_OK) {
        BK_LOGE(TAG, "mic init failed, retry...\r\n");
        rtos_delay_milliseconds(2000);
    }
    BK_LOGI(TAG, "mic ready, select=%u\r\n", (unsigned int)VOICE_MIC_SELECT);

    while (1) {
        bk_err_t ret = vad_run_once(VOICE_ASR_SERVER_IP, VOICE_ASR_SERVER_PORT,
                                    VOICE_SAMPLE_RATE, text, sizeof(text));

        if (ret == BK_OK && text[0] != '\0') {
            BK_LOGI(TAG, "asr: %s\r\n", text);

            word = NULL;
            if (text_match_find(text, &action, &word)) {
                BK_LOGI(TAG, "match word=%s action=%u\r\n", word, (unsigned int)action);
                if (dog_ctrl_set_action(action, out, sizeof(out))) {
                    BK_LOGI(TAG, "%s\r\n", out);
                }
            } else {
                BK_LOGI(TAG, "no match\r\n");
            }
        } else if (ret != BK_OK) {
            // 网络或采集失败时稍作等待，避免持续重试刷屏
            rtos_delay_milliseconds(500);
        }

        rtos_delay_milliseconds(50);
    }
}

void voice_control_init(void)
{
    bk_err_t ret = rtos_core1_create_thread(NULL, BEKEN_APPLICATION_PRIORITY, "voice",
                                            voice_task, VOICE_TASK_STACK, NULL);

    if (ret != BK_OK)
        BK_LOGE(TAG, "create voice task failed, ret=%d\r\n", ret);
}
