/*
 * 机器狗串口调试命令（CP 调试串口需加 ap_cmd 前缀）：
 *   ap_cmd dog action <0~9>   选择动作并同步默认表情
 *   ap_cmd dog face <0~6>     切换表情
 *   ap_cmd dog stop           停止当前动作
 *   ap_cmd dog status         查看动作、表情和校准偏差
 *   ap_cmd dog list           列出动作和表情编号
 *   ap_cmd set_angle 90 90 90 90  停止动作并设置四路舵机角度（自动叠加校准偏差）
 *   ap_cmd fix -1 -2 0 3      设置并保存四路舵机偏差到 NVS
 */
#include "uart_cli.h"

#include <stdio.h>
#include <string.h>
#include <cli.h>
#include <components/log.h>

#include "dog_ctrl.h"

#define TAG "servo_dog"

/* 把 CLI 参数重新拼成一行命令，交给 dog_ctrl_exec 统一解析 */
static void cli_run_command(const char *name, int argc, char **argv,
                            char *pcWriteBuffer, int xWriteBufferLen)
{
    char cmd[256];
    char out[512];
    size_t len;
    bool ok;

    snprintf(cmd, sizeof(cmd), "%s", name);
    len = strlen(cmd);
    for (int i = 1; i < argc && len + 1 < sizeof(cmd); i++) {
        int n = snprintf(cmd + len, sizeof(cmd) - len, " %s", argv[i]);

        if (n <= 0)
            break;
        len += (size_t)n;
        if (len >= sizeof(cmd))
            break;
    }

    ok = dog_ctrl_exec(cmd, out, sizeof(out));
    if (ok)
        BK_LOGI(TAG, "%s\r\n", out);
    else
        BK_LOGE(TAG, "%s\r\n", out);

    if (pcWriteBuffer && xWriteBufferLen > 0)
        snprintf(pcWriteBuffer, (size_t)xWriteBufferLen, "%s",
                 ok ? CLI_CMD_RSP_SUCCEED : CLI_CMD_RSP_ERROR);
}

static void cli_dog(char *pcWriteBuffer, int xWriteBufferLen, int argc, char **argv)
{
    cli_run_command("dog", argc, argv, pcWriteBuffer, xWriteBufferLen);
}

static void cli_set_angle(char *pcWriteBuffer, int xWriteBufferLen, int argc, char **argv)
{
    cli_run_command("set_angle", argc, argv, pcWriteBuffer, xWriteBufferLen);
}

static void cli_fix(char *pcWriteBuffer, int xWriteBufferLen, int argc, char **argv)
{
    cli_run_command("fix", argc, argv, pcWriteBuffer, xWriteBufferLen);
}

/* AP 侧命令名；从 CP 调试串口输入时由框架转发，需加 ap_cmd 前缀 */
static const struct cli_command s_commands[] = {
    {"dog", "action <0-9> | face <0-6> | stop | status | list", cli_dog},
    {"set_angle", "set four servo angles: set_angle <a1> <a2> <a3> <a4>", cli_set_angle},
    {"fix", "set servo fix offsets: fix <f1> <f2> <f3> <f4>", cli_fix},
};

void uart_cli_init(void)
{
    if (cli_register_commands(s_commands, sizeof(s_commands) / sizeof(s_commands[0])) != 0)
        BK_LOGE(TAG, "cli register failed\r\n");
}
