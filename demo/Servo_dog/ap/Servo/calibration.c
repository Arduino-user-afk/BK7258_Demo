/*
 * 舵机角度偏差校准与 NVS 保存（EasyFlash）。
 * 偏差值保存在 key "servo_fix" 中，格式为 4 个 int16_t。
 */
#include "calibration.h"

#include <string.h>
#include <components/log.h>
#include <easyflash.h>
#include "armstar.h"

#define TAG "servo_calib"

#define CALIB_KEY       "servo_fix"
#define CALIB_MAX_FIX   90          // 单路允许的最大偏差，避免叠加后完全反向

volatile int16_t fix_1 = 0;         // 1 号舵机偏差，单位度
volatile int16_t fix_2 = 0;         // 2 号舵机偏差，单位度
volatile int16_t fix_3 = 0;         // 3 号舵机偏差，单位度
volatile int16_t fix_4 = 0;         // 4 号舵机偏差，单位度

/* 限制单路偏差范围 */
static int16_t clamp_fix(int value)
{
    if (value < -CALIB_MAX_FIX)
        return -CALIB_MAX_FIX;
    if (value > CALIB_MAX_FIX)
        return CALIB_MAX_FIX;
    return (int16_t)value;
}

static void sync_fix_addr(void *addr, long size)
{
    if (SCB->CLIDR & SCB_CLIDR_DC_Msk) {
        SCB_CleanInvalidateDCache_by_Addr((uint32_t *)addr, (int32_t)size);
    }
}

/* 把四路偏差同步到动作函数直接使用的全局变量 */
static void set_fix_vars(const int16_t fix[4])
{
    fix_1 = clamp_fix(fix[0]);
    fix_2 = clamp_fix(fix[1]);
    fix_3 = clamp_fix(fix[2]);
    fix_4 = clamp_fix(fix[3]);
    // 网页任务和主循环可能在不同核心运行，写完后刷出 D-Cache 让另一核读到新值
    sync_fix_addr((void *)&fix_1, sizeof(fix_1));
    sync_fix_addr((void *)&fix_2, sizeof(fix_2));
    sync_fix_addr((void *)&fix_3, sizeof(fix_3));
    sync_fix_addr((void *)&fix_4, sizeof(fix_4));
}

/* 读取前清掉当前核心的 D-Cache 行，避免读到旧偏差 */
void servo_calib_sync(void)
{
    sync_fix_addr((void *)&fix_1, sizeof(fix_1));
    sync_fix_addr((void *)&fix_2, sizeof(fix_2));
    sync_fix_addr((void *)&fix_3, sizeof(fix_3));
    sync_fix_addr((void *)&fix_4, sizeof(fix_4));
}

void servo_calib_init(void)
{
    int16_t fix[4] = {0, 0, 0, 0};
    size_t saved = 0;
    size_t ret;

    // 驱动初始化一般已调用 easyflash_init，这里再确保一次
    if (easyflash_init() != EF_NO_ERR) {
        BK_LOGE(TAG, "easyflash init failed, use default fix=0\r\n");
        set_fix_vars(fix);
        return;
    }

    ret = ef_get_env_blob(CALIB_KEY, fix, sizeof(fix), &saved);
    if (ret != sizeof(fix) || saved != sizeof(fix)) {
        memset(fix, 0, sizeof(fix));
        set_fix_vars(fix);
        BK_LOGI(TAG, "no saved fix, default: 0 0 0 0\r\n");
        return;
    }

    set_fix_vars(fix);
    BK_LOGI(TAG, "loaded fix=%d %d %d %d\r\n",
            fix_1, fix_2, fix_3, fix_4);
}

void servo_calib_get(int16_t fix[4])
{
    if (!fix){
        return;
    }
    fix[0] = fix_1;
    fix[1] = fix_2;
    fix[2] = fix_3;
    fix[3] = fix_4;
}

bk_err_t servo_calib_save(const int16_t fix[4])
{
    int16_t tmp[4];
    EfErrCode ret;

    if (!fix)
        return BK_ERR_PARAM;

    for (uint8_t i = 0; i < 4; i++) {
        if (fix[i] < -CALIB_MAX_FIX || fix[i] > CALIB_MAX_FIX)
            return BK_ERR_PARAM;
        tmp[i] = fix[i];
    }

    ret = ef_set_env_blob(CALIB_KEY, tmp, sizeof(tmp));
    if (ret == EF_NO_ERR)
        ret = ef_save_env();
    if (ret != EF_NO_ERR) {
        BK_LOGE(TAG, "save fix failed, ret=%d\r\n", ret);
        return BK_FAIL;
    }

    set_fix_vars(tmp);
    BK_LOGI(TAG, "saved fix=%d %d %d %d\r\n",
            fix_1, fix_2, fix_3, fix_4);
    return BK_OK;
}

int servo_calib_apply(uint8_t channel, int angle)
{
    int value = angle;

    if (channel == 0)
        value += fix_1;
    else if (channel == 1)
        value += fix_2;
    else if (channel == 2)
        value += fix_3;
    else if (channel == 3)
        value += fix_4;
    if (value < 0)
        value = 0;
    if (value > 180)
        value = 180;
    return value;
}
