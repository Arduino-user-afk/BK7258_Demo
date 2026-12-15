#include "bk_private/bk_init.h"
#include <components/system.h>
#include <os/os.h>
#include <modules/pm.h>
#include <driver/pwr_clk.h>

extern void rtos_set_user_app_entry(beken_thread_function_t entry);

/* CP 用户应用启动时投票请求电源管理模块启动 CP1。 */
void user_app_main(void)
{
    bk_pm_module_vote_boot_cp1_ctrl(PM_BOOT_CP1_MODULE_NAME_APP, PM_POWER_MODULE_STATE_ON);
}

int main(void)
{
    /* 先注册 CP 用户入口，再初始化 CP 系统。 */
    rtos_set_user_app_entry((beken_thread_function_t)user_app_main);
    bk_init();
    return 0;
}