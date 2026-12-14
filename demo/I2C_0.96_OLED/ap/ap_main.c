#include "bk_private/bk_init.h"

#include <components/log.h>
#include <os/os.h>

#include "oled.h"
#include "OLED_Data.h"

#define TAG "oled_i2c_demo"

static bk_err_t oled_refresh(void)
{
	bk_err_t ret = OLED_Update();
	if (ret != BK_OK) {
		BK_LOGE(TAG, "OLED I2C 刷新失败，错误码=%d\r\n", ret);
	}
	return ret;
}

int main(void)
{
	bk_err_t ret = bk_init();
	if (ret != BK_OK) {
		BK_LOGE(TAG, "系统初始化失败，错误码=%d\r\n", ret);
		return -1;
	}

	ret = OLED_Init();
	if (ret != BK_OK) {
		BK_LOGE(TAG, "OLED/I2C 初始化失败，错误码=%d\r\n", ret);
		return -1;
	}
	BK_LOGI(TAG, "OLED 初始化完成，使用 I2C1:P0=SCL、P1=SDA\r\n");

	/* 第一屏：测试字符、数字、UTF-8 示例字形、图像和格式化输出。 */
	OLED_ShowChar(0, 0, 'A', OLED_8X16);
	OLED_ShowString(16, 0, "Hello World!", OLED_8X16);
	OLED_ShowChar(0, 18, 'A', OLED_6X8);
	OLED_ShowString(16, 18, "Hello World!", OLED_6X8);
	OLED_ShowNum(0, 28, 12345, 5, OLED_6X8);
	OLED_ShowSignedNum(40, 28, -66, 2, OLED_6X8);
	OLED_ShowHexNum(70, 28, 0xA5A5, 4, OLED_6X8);
	OLED_ShowBinNum(0, 38, 0xA5, 8, OLED_6X8);
	OLED_ShowFloatNum(60, 38, 123.45, 3, 2, OLED_6X8);
	OLED_ShowString(0, 48, "Hello,世界。", OLED_8X16);
	OLED_ShowImage(96, 48, 16, 16, Diode);
	OLED_Printf(96, 18, OLED_6X8, "[%02d]", 6);

	ret = oled_refresh();
	if (ret != BK_OK) return -1;
	rtos_delay_milliseconds(3000);

	/* 第二屏：验证点读写、直线、矩形、三角形、圆、椭圆和圆弧。 */
	OLED_Clear();
	OLED_DrawPoint(5, 8);
	OLED_ShowString(10, 4, OLED_GetPoint(5, 8) ? "YES" : "NO ", OLED_6X8);
	OLED_DrawLine(40, 0, 127, 15);
	OLED_DrawLine(40, 15, 127, 0);
	OLED_DrawRectangle(0, 20, 12, 15, OLED_UNFILLED);
	OLED_DrawRectangle(0, 40, 12, 15, OLED_FILLED);
	OLED_DrawTriangle(20, 20, 40, 25, 30, 35, OLED_UNFILLED);
	OLED_DrawTriangle(20, 40, 40, 45, 30, 55, OLED_FILLED);
	OLED_DrawCircle(55, 27, 8, OLED_UNFILLED);
	OLED_DrawCircle(55, 47, 8, OLED_FILLED);
	OLED_DrawEllipse(82, 27, 12, 8, OLED_UNFILLED);
	OLED_DrawEllipse(82, 47, 12, 8, OLED_FILLED);
	OLED_DrawArc(110, 18, 15, 25, 125, OLED_UNFILLED);
	OLED_DrawArc(110, 38, 15, 25, 125, OLED_FILLED);

	ret = oled_refresh();
	if (ret != BK_OK) return -1;
	rtos_delay_milliseconds(3000);

	/* 循环反转各个 16 像素高区域，最后反转整个显存。 */
	while (1) {
		for (uint8_t page = 0; page < 4; ++page) {
			OLED_ReverseArea(0, page * 16, OLED_WIDTH, 16);
			if (oled_refresh() != BK_OK) return -1;
			rtos_delay_milliseconds(1000);
			OLED_ReverseArea(0, page * 16, OLED_WIDTH, 16);
		}

		OLED_Reverse();
		if (oled_refresh() != BK_OK) 
		return -1;
		rtos_delay_milliseconds(1000);
	}
}
