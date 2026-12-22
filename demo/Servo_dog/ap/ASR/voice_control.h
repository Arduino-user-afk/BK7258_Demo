#ifndef VOICE_CONTROL_H
#define VOICE_CONTROL_H

/*
 * 语音控制配置：
 *   WiFi STA 用于连接局域网内的 FunASR 服务，bk7258_web SoftAP 同时保留；
 *   使用前把 SSID、密码和电脑/服务器 IP 改成实际环境。
 */
#define VOICE_WIFI_SSID         "KY-7789"
#define VOICE_WIFI_PASSWORD     "1234567890"
#define VOICE_ASR_SERVER_IP     "192.168.1.100"
#define VOICE_ASR_SERVER_PORT   8000

/* 麦克风类型：0=ES8311（P42/P43 软件 I2C），1=INMP441（I2S group1 P40/P41/P42） */
#define VOICE_MIC_SELECT        0
#define VOICE_SAMPLE_RATE       16000

/* 启动语音识别控制任务：WiFi STA + 麦克风采集 + VAD + FunASR + 词条匹配 + 动作控制 */
void voice_control_init(void);

#endif
