//Online_ASR：麦克风采集音频，经 VAD 检测整句后流式上传 FunASR，
//不保存本地文件，识别结果直接打印到串口。
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include "asr_net.h"
#include "mic.h"
#include "vad.h"

#define TAG "ASR_TXT"
#define WIFI_SSID           "KY-7789"// 改成当前连接的局域网 SSID
#define WIFI_PASSWORD       "1234567890"// 改成当前连接的局域网密码
#define ASR_SERVER_IP       "192.168.1.100"   // 改成运行 FunASR 电脑的局域网 IP,如有服务器请修改为服务器 IP
#define ASR_SERVER_PORT     8000            // 改成运行 FunASR的端口
#define MIC_SELECT          0               // 0=ES8311，1=INMP441
#define SAMPLE_RATE         16000
#define TEXT_MAX_LEN        160             // 识别结果最大长度

int main(void)
{
    bk_init();
    while (asr_net_wifi_connect(WIFI_SSID, WIFI_PASSWORD) != BK_OK) {
        BK_LOGE(TAG, "wifi connect failed, retry...\r\n");
        rtos_delay_milliseconds(1000);
    }

    while (mic_init(MIC_SELECT) != BK_OK) {
        BK_LOGE(TAG, "mic init failed, retry...\r\n");
        rtos_delay_milliseconds(2000);
    }

    while (1) {
        char text[TEXT_MAX_LEN];

        if (vad_run_once(ASR_SERVER_IP, ASR_SERVER_PORT, SAMPLE_RATE,
                         text, sizeof(text)) == BK_OK && text[0] != '\0') {
            BK_LOGI(TAG, "%s\r\n", text);
        }
        rtos_delay_milliseconds(50);
    }

    return 0;
}
