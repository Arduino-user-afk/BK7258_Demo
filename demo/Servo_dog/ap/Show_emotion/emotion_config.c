#include "emotion_config.h"
#include "oled.h"

#include <stdbool.h>
#include <components/log.h>

#define TAG "emotion"

volatile uint16_t Face_Mode = 0;
static bool s_oled_ready = false;

// 按 Face_Mode 选择整屏表情并刷新
void Face_Config(void)
{
	static const uint8_t *const faces[6] = {
		Face_sleep,      //0 睡觉
		Face_stare,      //1 瞪大眼
		Face_happy,      //2 快乐
		Face_mania,      //3 狂热
		Face_very_happy, //4 非常快乐
		Face_eyes,       //5 眼睛
	};

	if (Face_Mode >= 6)
		return;

	if (!s_oled_ready) {
		bk_err_t ret = OLED_Init();
		if (ret != BK_OK) {
			BK_LOGE(TAG, "OLED init failed, ret=%d\r\n", ret);
			return;
		}
		s_oled_ready = true;
	}

	OLED_Clear();
	OLED_ShowImage(0,0,128,64,faces[Face_Mode]);//睡觉/瞪大眼/快乐/狂热/非常快乐/眼睛
	if (OLED_Update() != BK_OK) {
		// 刷新失败时下次命令重新初始化 OLED
		s_oled_ready = false;
		BK_LOGE(TAG, "OLED update failed\r\n");
	}
}
