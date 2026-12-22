#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>

#include "local_asr.h"

#define TAG "LOCAL_ASR"

/* C++ 全局构造函数表，由链接脚本提供 */
extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);

/* -nostdlib 下缺少 crtbegin/crti 提供的符号，这里补齐 C++ 静态初始化所需定义 */
void *__dso_handle = &__dso_handle;
void _init(void) {}
void _fini(void) {}

/* 执行 C++ 全局构造函数，模型句柄和 TFLite 张量指针依赖这些构造函数初始化 */
static void cpp_init_array(void)
{
    for (void (**p)(void) = __init_array_start; p < __init_array_end; p++)
        (*p)();
}

int main(void)
{
    bk_init();
    cpp_init_array();
    BK_LOGI(TAG, "READY: Local_ASR start\r\n");

    // 创建本地唤醒词识别任务：ES8311 采集音频，识别词条后串口打印
    local_asr_start();
    return 0;
}
