// ES8311 + NS4150B 麦克风采集/输出环回测试
// 串口切换方式（CP 调试串口需要 ap_cmd 前缀）：ap_cmd mode_1 / ap_cmd mode_2
#include "bk_private/bk_init.h"
#include <components/system.h>
#include <components/log.h>
#include <os/os.h>
#include <cli.h>
#include "es8311.h"
#include "es8311_reg.h"

#define TAG "ES8311_TEST"

#define TEST_MODE_MCU       1   // 方式 1：MCU 转发
#define TEST_MODE_CODEC     2   // 方式 2：ES8311 内部 ADC->DAC

static volatile uint8_t s_mode = 0;  // 当前模式：0=未启动/待机，1=方式 1，2=方式 2

/*
 * CLI 命令 ap_cmd mode_1：切换到方式 1（MCU 软件转发回环）。
 * pcWriteBuffer/xWriteBufferLen：CLI 响应缓冲；argc/argv：命令参数（本命令不使用）。
 * 清除 ES8311 寄存器 0x44 并切换主循环处理函数。
 */
static void cli_mode_1(char *pcWriteBuffer, int xWriteBufferLen, int argc, char **argv)
{
    bk_err_t ret;
    (void)xWriteBufferLen;
    (void)argc;
    (void)argv;

    // 如果上电时设备没接好导致初始化失败，发命令时再尝试初始化一次
    if (!es8311_is_ready()) {
        ret = es8311_init();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "ES8311 init failed, check device connection\n");
            os_memcpy(pcWriteBuffer, CLI_CMD_RSP_ERROR, os_strlen(CLI_CMD_RSP_ERROR));
            return;
        }
    }

    ret = es8311_mode1_enter();
    if (ret == BK_OK) {
        s_mode = TEST_MODE_MCU;
        os_memcpy(pcWriteBuffer, CLI_CMD_RSP_SUCCEED, os_strlen(CLI_CMD_RSP_SUCCEED));
    } else {
        os_memcpy(pcWriteBuffer, CLI_CMD_RSP_ERROR, os_strlen(CLI_CMD_RSP_ERROR));
    }
}

/*
 * CLI 命令 ap_cmd mode_2：切换到方式 2（ES8311 内部 ADC->DAC 寄存器回环）。
 * pcWriteBuffer/xWriteBufferLen：CLI 响应缓冲；argc/argv：命令参数（本命令不使用）。
 * 置位 ES8311 寄存器 0x44 bit7，并切换主循环处理函数。
 */
static void cli_mode_2(char *pcWriteBuffer, int xWriteBufferLen, int argc, char **argv)
{
    bk_err_t ret;

    (void)xWriteBufferLen;
    (void)argc;
    (void)argv;

    // 如果上电时设备没接好导致初始化失败，发命令时再尝试初始化一次
    if (!es8311_is_ready()) {
        ret = es8311_init();
        if (ret != BK_OK) {
            BK_LOGE(TAG, "ES8311 init failed, check device connection\n");
            os_memcpy(pcWriteBuffer, CLI_CMD_RSP_ERROR, os_strlen(CLI_CMD_RSP_ERROR));
            return;
        }
    }

    ret = es8311_reg_mode2_enter();
    if (ret == BK_OK) {
        s_mode = TEST_MODE_CODEC;
        os_memcpy(pcWriteBuffer, CLI_CMD_RSP_SUCCEED, os_strlen(CLI_CMD_RSP_SUCCEED));
    } else {
        os_memcpy(pcWriteBuffer, CLI_CMD_RSP_ERROR, os_strlen(CLI_CMD_RSP_ERROR));
    }
}

// AP 侧命令名为 mode_1 / mode_2；从 CP 调试串口输入时框架会自动加 ap_cmd 前缀转发
static const struct cli_command s_commands[] = {
    {"mode_1", "MCU software loopback: I2S RX -> MCU -> I2S TX", cli_mode_1},
    {"mode_2", "ES8311 internal ADC2DAC register loopback", cli_mode_2},
};

/*
 * 初始化失败后保持静默等待，不能从 main 返回：
 * Armino 中 main 返回会被系统当成任务结束而触发重启，导致没有接设备时一直重启刷日志。
 */
static void app_fail_halt(void)
{
    while (1)
        rtos_delay_milliseconds(1000);
}

int main(void)
{
    bk_err_t ret;
    bk_init();  // 初始化 SDK 基础驱动（OS/时钟/串口/GPIO 等）

    BK_LOGI(TAG, "ES8311 + NS4150B loopback test start!\n");
    BK_LOGI(TAG, "wiring: SCL=P42 SDA=P43 SCLK=P6 LRCK=P7 DOUT=P8 DIN=P9 MCLK=P28\n");

    // 先注册 CLI 命令：即使设备未接入初始化失败，串口仍然能识别 mode_1/mode_2
    if (cli_register_commands(s_commands, sizeof(s_commands) / sizeof(s_commands[0])) != 0) {
        BK_LOGE(TAG, "cli register failed\n");
        app_fail_halt();
    }

    ret = es8311_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "ES8311 init failed, ret=%d, device not connected? "
                "plug device then send 'ap_cmd mode_1' to retry\n", ret);
        // 不返回 main，进入下方待机循环；串口命令会重新初始化并设置 s_mode
    } else {
        // 初始化成功后默认进入方式 1
        ret = es8311_mode1_enter();
        if (ret == BK_OK) {
            s_mode = TEST_MODE_MCU;
            BK_LOGI(TAG, "ready: mode_1 default, send 'ap_cmd mode_1' or 'ap_cmd mode_2'\n");
        } else {
            BK_LOGE(TAG, "enter mode_1 failed, ret=%d\n", ret);
        }
    }

    while (1) {
        if (s_mode == TEST_MODE_MCU)
            es8311_mode1_process();         // 方式 1：读 RX -> MCU 转发 -> 写 TX
        else if (s_mode == TEST_MODE_CODEC)
            es8311_reg_mode2_process();     // 方式 2：芯片内部回环，MCU 只维持 I2S 时钟

        rtos_delay_milliseconds(5);         // 5ms 周期，对应 16kHz 下 80 帧数据
    }

    return 0;
}
