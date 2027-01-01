#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>

#include "tft_lcd.h"

#define TAG "TFT_LCD_Test"

int main(void)
{
    bk_init();
    BK_LOGI(TAG, "READY: start ST7789 240x240 test\r\n");

    tft_init();
    BK_LOGI(TAG, "ST7789 init done\r\n");
while(1){
    // 依次刷红/绿/橙（避开彩条的 R/G/B/Y/C/M 六色），确认全屏、颜色和刷新正常
    tft_fill_screen(0xF800);
    rtos_delay_milliseconds(50);
    tft_fill_screen(0x07E0);
    rtos_delay_milliseconds(50);
    tft_fill_screen(0xFFFF);
    rtos_delay_milliseconds(50);

    // 最后显示六条竖向彩条，方便检查 240x240 边界和方向
    tft_draw_color_bars();
    BK_LOGI(TAG, "color bars done\r\n");
    }
    //return 0;
}
