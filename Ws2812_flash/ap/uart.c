#include "uart.h"

#include "ws2812.h"

#include <components/log.h>
#include <os/os.h>

#if CONFIG_CLI
#include "cli.h"
#include <stdlib.h>
#endif

#define TAG "led_flash"

/* 数字演示模式的默认间隔都在这里调整，单位为毫秒。 */
#define LED_FLASH_WIPE_INTERVAL_MS       300 /* 模式 2：单色流水每颗灯的停留时间。 */
#define LED_FLASH_DIY_INTERVAL_MS        500 /* 模式 3：多色流水每颗灯的停留时间。 */
#define LED_FLASH_FADE_STEP_INTERVAL_MS   30 /* 模式 4：渐变每次颜色变化后的等待时间。 */
#define LED_FLASH_FADE_COLOR_HOLD_MS     500 /* 模式 4：每段渐变完成后停留时间。 */

#if CONFIG_CLI
/*
 * 显示串口命令的格式和可用效果。
 * 主命令中的数字 1~4 对应 四种效果。
 */
static void led_flash_cli_help(void)
{
    BK_LOGI(TAG, "命令列表:\r\n");
    BK_LOGI(TAG, "从 CP 串口控制 AP 时请加前缀，例如：ap_cmd led_flash 0\r\n");
    BK_LOGI(TAG, "led_flash 0                         全灭\r\n");
    BK_LOGI(TAG, "led_flash 1                         全灯红色\r\n");
    BK_LOGI(TAG, "led_flash 2                         绿色累积流水，步进%dms\r\n",
            LED_FLASH_WIPE_INTERVAL_MS);
    BK_LOGI(TAG, "led_flash 3                         预设多色累积流水，步进%dms\r\n",
            LED_FLASH_DIY_INTERVAL_MS);
    BK_LOGI(TAG, "led_flash 4                         播放一轮颜色渐变，步进%dms\r\n",
            LED_FLASH_FADE_STEP_INTERVAL_MS);
    BK_LOGI(TAG, "led_flash color R G B               设置整条灯带颜色\r\n");
    BK_LOGI(TAG, "led_flash set 编号 R G B             设置单灯并立即更新\r\n");
    BK_LOGI(TAG, "led_flash wipe R G B 间隔毫秒        单色累积流水\r\n");
    BK_LOGI(TAG, "led_flash diy 间隔毫秒              预设多色流水\r\n");
    BK_LOGI(TAG, "led_flash fade R1 G1 B1 R2 G2 B2 延迟 渐变\r\n");
    BK_LOGI(TAG, "led_flash brightness 数值            设置亮度上限(0~255)\r\n");
}

/*
 * 将十进制命令参数转换为无符号整数，并限制其最大值。
 * 拒绝空参数、负数、非数字尾缀以及超出范围的值，防止错误输入被截断。
 */
static bool led_flash_parse_number(const char *text, uint32_t maximum, uint32_t *value)
{
    char *end = NULL;
    unsigned long parsed;

    if (text == NULL || text[0] == '\0' || text[0] == '-') {
        return false;
    }

    parsed = strtoul(text, &end, 10);
    if (end == text || *end != '\0' || parsed > maximum) {
        return false;
    }

    *value = (uint32_t)parsed;
    return true;
}

/*
 * 统一报告命令执行结果。失败时输出错误码，成功时输出完成提示，
 * 让串口用户能区分命令结束与灯带帧发送失败。
 */
static void led_flash_cli_report(const char *operation, bk_err_t ret)
{
    if (ret != BK_OK) {
        BK_LOGE(TAG, "%s 执行失败，错误码=%d\r\n", operation, ret);
        return;
    }

    BK_LOGI(TAG, "%s 执行完成\r\n", operation);
}

/*
 * 播放红→绿→蓝→白→红渐变序列。
 * 渐变步进间隔和色段停留时间分别由文件顶部的
 * LED_FLASH_FADE_STEP_INTERVAL_MS、LED_FLASH_FADE_COLOR_HOLD_MS 控制。
 * 调大步进间隔会让颜色变化更慢；调大色段停留时间只延长纯色停留。
 * 串口命令只执行一轮，播放结束后返回命令行。
 */
static bk_err_t led_flash_play_fade_cycle(void)
{
    static const uint8_t colors[][3] = {
        {255, 0, 0},
        {0, 255, 0},
        {0, 0, 255},
        {255, 255, 255},
        {255, 0, 0},
    };

    for (uint32_t i = 0; i + 1 < sizeof(colors) / sizeof(colors[0]); i++) {
        bk_err_t ret = Simple_Fade(colors[i][0], colors[i][1], colors[i][2],
                                   colors[i + 1][0], colors[i + 1][1],
                                   colors[i + 1][2],
                                   LED_FLASH_FADE_STEP_INTERVAL_MS);
        if (ret != BK_OK) {
            return ret;
        }
        rtos_delay_milliseconds(LED_FLASH_FADE_COLOR_HOLD_MS);
    }

    return BK_OK;
}

/*
 * 解析并执行 led_flash 串口命令。
 * 支持 STM32 示例对应的 0~4 编号模式，也支持自定义颜色、单灯设置、
 * 两种流水、渐变和运行时亮度配置。模式 2/3 的默认间隔分别由
 * LED_FLASH_WIPE_INTERVAL_MS、LED_FLASH_DIY_INTERVAL_MS 控制；调大后
 * 每颗灯停留更久，整段时长也随之增加。效果在 CLI 任务中同步执行。
 */
static void led_flash_cli_command(char *pcWriteBuffer, int xWriteBufferLen,
                                  int argc, char **argv)
{
    uint32_t values[7];
    bk_err_t ret;

    (void)pcWriteBuffer;
    (void)xWriteBufferLen;

    if (argc < 2 || os_strcmp(argv[1], "help") == 0) {
        led_flash_cli_help();
        return;
    }

    if (argc == 2 &&
        (os_strcmp(argv[1], "0") == 0 || os_strcmp(argv[1], "off") == 0)) {
        ret = Color_LED(0, 0, 0);
    } else if (argc == 2 && os_strcmp(argv[1], "1") == 0) {
        ret = Color_LED(255, 0, 0);
    } else if (argc == 2 && os_strcmp(argv[1], "2") == 0) {
        ret = Color_Wipe(0, 255, 0, LED_FLASH_WIPE_INTERVAL_MS);
    } else if (argc == 2 && os_strcmp(argv[1], "3") == 0) {
        ret = Color_Wipe_DIY(LED_FLASH_DIY_INTERVAL_MS);
    } else if (argc == 2 && os_strcmp(argv[1], "4") == 0) {
        ret = led_flash_play_fade_cycle();
    } else if (os_strcmp(argv[1], "color") == 0 && argc == 5) {
        for (uint32_t i = 0; i < 3; i++) {
            if (!led_flash_parse_number(argv[i + 2], UINT8_MAX, &values[i])) {
                led_flash_cli_help();
                return;
            }
        }
        ret = Color_LED(values[0], values[1], values[2]);
    } else if (os_strcmp(argv[1], "set") == 0 && argc == 6) {
        if (!led_flash_parse_number(argv[2], WS2812_LED_COUNT - 1, &values[0])) {
            led_flash_cli_help();
            return;
        }
        for (uint32_t i = 0; i < 3; i++) {
            if (!led_flash_parse_number(argv[i + 3], UINT8_MAX, &values[i + 1])) {
                led_flash_cli_help();
                return;
            }
        }
        ret = Set_LED_Color(values[0], values[1], values[2], values[3]);
        if (ret == BK_OK) {
            ret = WS2812_Update();
        }
    } else if (os_strcmp(argv[1], "wipe") == 0 && argc == 6) {
        for (uint32_t i = 0; i < 3; i++) {
            if (!led_flash_parse_number(argv[i + 2], UINT8_MAX, &values[i])) {
                led_flash_cli_help();
                return;
            }
        }
        if (!led_flash_parse_number(argv[5], 60000, &values[3])) {
            led_flash_cli_help();
            return;
        }
        ret = Color_Wipe(values[0], values[1], values[2], values[3]);
    } else if (os_strcmp(argv[1], "diy") == 0 && argc == 3) {
        if (!led_flash_parse_number(argv[2], 60000, &values[0])) {
            led_flash_cli_help();
            return;
        }
        ret = Color_Wipe_DIY(values[0]);
    } else if (os_strcmp(argv[1], "fade") == 0 && argc == 9) {
        for (uint32_t i = 0; i < 6; i++) {
            if (!led_flash_parse_number(argv[i + 2], UINT8_MAX, &values[i])) {
                led_flash_cli_help();
                return;
            }
        }
        if (!led_flash_parse_number(argv[8], 60000, &values[6])) {
            led_flash_cli_help();
            return;
        }
        ret = Simple_Fade(values[0], values[1], values[2],
                          values[3], values[4], values[5], values[6]);
    } else if (os_strcmp(argv[1], "brightness") == 0 && argc == 3) {
        if (!led_flash_parse_number(argv[2], UINT8_MAX, &values[0])) {
            led_flash_cli_help();
            return;
        }
        ret = WS2812B_SetBrightness(values[0]);
        if (ret == BK_OK) {
            ret = WS2812_Update();
        }
    } else {
        led_flash_cli_help();
        return;
    }

    led_flash_cli_report(argv[1], ret);
}

/* 将灯效命令注册到 SDK 的串口命令行。 */
static bk_err_t led_flash_cli_register(void)
{
    static const struct cli_command command = {
        "led_flash",
        "led_flash [help|0|1|2|3|4|color|set|wipe|diy|fade|brightness]",
        led_flash_cli_command,
    };

    return cli_register_commands(&command, 1) == 0 ? BK_OK : BK_FAIL;
}
#endif

/*
 * 串口模块初始化入口。CLI 启用时注册 led_flash 命令；
 * 若工程关闭 CLI，则明确返回失败，避免应用看似启动成功却无法接收命令。
 */
bk_err_t uart_cli_init(void)
{
#if CONFIG_CLI
    return led_flash_cli_register();
#else
    return BK_FAIL;
#endif
}
