/*
 * BK7258 TF 卡 SPI 模式读写示例入口
 *
 * 数据通路：
 *   TF 卡(SPI 模式) -> SPI1 主机驱动 -> FatFs -> VFS -> open/read/write
 *
 * 引脚分配（对应 TF1 卡座和原理图）：
 *   GPIO2  -> TF1 pin5 CLK（SPI1_SCK）
 *   GPIO3  -> TF1 pin2 CD/DAT3（SPI1_CSN，驱动中作软件片选 CS）
 *   GPIO4  -> TF1 pin3 CMD（SPI1_MOSI）
 *   GPIO5  -> TF1 pin7 DATA0（SPI1_MISO）
 *   GPIO15 -> TF1 pin9 CD#（卡检测，R17 10K 上拉，插卡低电平）
 *   TF1 pin4 -> 3.3V，pin6/10~13 -> GND，pin1/8 悬空
 */

#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>

#include "sd_card_spi.h"

#define TAG "SDCardSPI"

int main(void)
{
    int ret;

    bk_init();

    BK_LOGI(TAG, "SPI TF card demo start!\r\n");
    BK_LOGI(TAG, "P2=CLK, P3=CS, P4=MOSI, P5=MISO, P15=CD\r\n");

    // 没插卡或初始化失败时，每隔 2 秒重试一次
    while (sd_mount() != 0) {
        BK_LOGW(TAG, "SD card SPI mount failed, check card/wiring, retry in 2s\r\n");
        rtos_delay_milliseconds(2000);
    }

    ret = run_demo();
    if (ret != 0) {
        BK_LOGE(TAG, "SD card SPI read/write test failed\r\n");
    } else {
        BK_LOGI(TAG, "SD card SPI read/write test passed\r\n");
    }

    sd_unmount();

    // 示例只执行一次，之后保持主任务存活
    while (1) {
        rtos_delay_milliseconds(5000);
    }

    return 0;
}
