#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <lvgl.h>

#include "tft_lcd.h"
#include "lv_port.h"
#include "shore_cmd.h"
#include "net_time.h"
#include "ui/shore_ui.h"

#define TAG "Lvgl_clock"

int main(void)
{
    bk_init();

    tft_init();

    lv_port_init();

    // 与模拟器参考配置一致：20:41、白屿湾、矩形全屏、真实走时
    shore_config_t cfg = SHORE_DEFAULT;
    cfg.minute = 1241;
    cfg.speed = 1;
    cfg.playing = true;
    cfg.bay = 0;
    cfg.shape = SHORE_RECT;
    cfg.theme = SHORE_DEEP;
    cfg.panorama = false;
    cfg.still = false;
    shore_ui_t *ui = shore_create(lv_scr_act(), &cfg);
    if (!ui) {
        BK_LOGE(TAG, "shore_create failed\r\n");
        return 0;
    }
    shore_cmd_init(ui);

    // 首帧完整渲染完成后再开背光，避免看到花屏（不再额外整屏清屏，省约 1.3s）
    lv_refr_now(NULL);
    tft_backlight(1);

    // 默认 NTP 实时时钟，联网后自动校准；未联网时按用户自定义时钟走时
    net_time_init(ui);
    BK_LOGI(TAG, "shore clock ready, texture %u bytes\r\n",
            (unsigned)shore_texture_bytes(ui));

    lv_port_run();
    return 0;
}
