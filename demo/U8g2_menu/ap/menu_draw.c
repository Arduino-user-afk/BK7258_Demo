#include "menu_draw.h"

#include <soc/soc.h>
#include <driver/i2c.h>
#include <driver/gpio.h>
#include <components/log.h>
#include <os/os.h>
#include <string.h>

#include "key_scan.h"
#include "gpio_driver.h"
#include "u8g2.h"

#define TAG "u8g2_menu"

typedef struct menu_item menu_item_t;

//每个菜单节点可以有子节点；children 为 NULL 的节点是可查看的叶子项
struct menu_item {
    const char *label;                  //菜单中显示的名称，字符串按 UTF-8 编码
    const menu_item_t *children;        //子菜单数组；NULL 表示没有下一级菜单
    uint8_t child_count;                // 子菜单项目数，用于循环移动和边界检查
    const char *description;            // 叶子项目详情页的说明；可为 NULL
};

//Display -> Mode 下的叶子项；长按下键会显示其名称和说明
static const menu_item_t s_mode_items[] = {
    {"Normal", NULL, 0, "Normal display\nmode"},
    {"Inverse", NULL, 0, "Inverse display\nmode"},
};

//Display -> Contrast 下的叶子项
static const menu_item_t s_contrast_items[] = {
    {"Low", NULL, 0, "Low contrast\nselected"},
    {"Medium", NULL, 0, "Medium contrast\nselected"},
    {"High", NULL, 0, "High contrast\nselected"},
};

//设置页中的定时器选项
static const menu_item_t s_sleep_items[] = {
    {"Off", NULL, 0, "Sleep timer disabled"},
    {"1 minute", NULL, 0, "Sleep after 1\nminute"},
    {"5 minutes", NULL, 0, "Sleep after 5\nminutes"},
};

//Display 菜单：Mode/Contrast 继续进入下一层，Backlight 显示详情
static const menu_item_t s_display_items[] = {
    {"Mode", s_mode_items, sizeof(s_mode_items) / sizeof(s_mode_items[0]), NULL},
    {"Contrast", s_contrast_items, sizeof(s_contrast_items) / sizeof(s_contrast_items[0]), NULL},
    {"Backlight", NULL, 0, "Backlight setting\nselected"},
};

//Settings 菜单：Sleep timer 继续进入下一层，其余项目显示详情
static const menu_item_t s_settings_items[] = {
    {"Sleep timer", s_sleep_items, sizeof(s_sleep_items) / sizeof(s_sleep_items[0]), NULL},
    {"Language", NULL, 0, "Language setting\nselected"},
    {"Reset", NULL, 0, "Reset option\nselected"},
};

//Device info 菜单，项目均为叶子项
static const menu_item_t s_info_items[] = {
    {"Model", NULL, 0, "BK7258 development\nboard"},
    {"Firmware", NULL, 0, "U8g2 menu demo"},
};

//About 菜单，项目均为叶子项
static const menu_item_t s_about_items[] = {
    {"U8g2", NULL, 0, "Universal graphics\nlibrary"},
    {"Controls", NULL, 0, "GPIO17 up,\nGPIO16 down"},
};

//菜单树根节点。菜单深度最大为两层子菜单，详情页不计入菜单深度
static const menu_item_t s_root_items[] = {
    {"Display", s_display_items, sizeof(s_display_items) / sizeof(s_display_items[0]), NULL},
    {"Settings", s_settings_items, sizeof(s_settings_items) / sizeof(s_settings_items[0]), NULL},
    {"Device info", s_info_items, sizeof(s_info_items) / sizeof(s_info_items[0]), NULL},
    {"About", s_about_items, sizeof(s_about_items) / sizeof(s_about_items[0]), NULL},
};

static u8g2_t s_u8g2;                                  //U8g2 显示状态与全屏显存
static uint8_t s_i2c_tx_buffer[64];                    //暂存一笔 U8g2 I2C 传输的数据
static uint8_t s_i2c_tx_length;                        //当前暂存数据的字节数，缓冲区最多 64 字节
static bk_err_t s_i2c_transfer_error = BK_OK;          //最近一次 U8g2 传输错误，供上层检查
static uint8_t s_menu_depth;                           //当前菜单层级：0 为根菜单
static const menu_item_t *s_menu_stack[3];             //根菜单和最多两级子菜单的数组地址
static uint8_t s_menu_count[3];                        //对应层级的菜单项目数
static uint8_t s_selection[3];                         //每层各自记住的选中项目索引
static const char *s_title_stack[3];                   //各层标题，返回时恢复父层标题
static const menu_item_t *s_detail_item;               //非 NULL 表示当前显示叶子项详情

/*
 * U8g2 的底层 I2C 回调。START/SEND 阶段先把控制字节和数据合并到缓冲区，
 * END 阶段再通过 BK7258 I2C1 发出，避免把同一段 OLED 数据拆成多笔传输。
 */
static uint8_t u8g2_i2c_byte_callback(u8x8_t *u8x8, uint8_t message, uint8_t arg_int, void *arg_ptr)
{
    switch (message) {
    case U8X8_MSG_BYTE_INIT:
        return 1;

    case U8X8_MSG_BYTE_START_TRANSFER:
        s_i2c_tx_length = 0;
        return 1;

    case U8X8_MSG_BYTE_SEND: {
        uint8_t *data = (uint8_t *)arg_ptr;
        if (arg_int > sizeof(s_i2c_tx_buffer) - s_i2c_tx_length) {
            s_i2c_transfer_error = BK_ERR_NO_MEM;
            BK_LOGE(TAG, "U8g2 I2C packet exceeds buffer capacity\r\n");
            return 0;
        }

        memcpy(&s_i2c_tx_buffer[s_i2c_tx_length], data, arg_int);
        s_i2c_tx_length += arg_int;
        return 1;
    }

    case U8X8_MSG_BYTE_END_TRANSFER:
        if (s_i2c_transfer_error != BK_OK) {
            return 0;
        }
        if (s_i2c_tx_length == 0) {
            return 1;
        }

        /* U8g2 已把 0x00 命令控制字节或 0x40 数据控制字节放入缓冲区。 */
        s_i2c_transfer_error = bk_i2c_master_write(I2C_ID_1, u8x8_GetI2CAddress(u8x8) >> 1, 
        s_i2c_tx_buffer, s_i2c_tx_length, 100);

        if (s_i2c_transfer_error == BK_OK && !bk_i2c_get_busstate(I2C_ID_1)) 
        {
            s_i2c_transfer_error = BK_ERR_I2C_SM_BUS_BUSY;
        }

        if (s_i2c_transfer_error != BK_OK) {

            BK_LOGE(TAG, "OLED I2C transfer failed: %d\r\n", s_i2c_transfer_error);
            return 0;
        }

        s_i2c_tx_length = 0;
        return 1;

    case U8X8_MSG_BYTE_SET_DC:
        return 1;

    default:
        return 0;
    }
}

/*
 * 提供 U8g2 所需的 GPIO/延时回调。本模块没有连接 OLED 独立复位脚，
 * 因而 GPIO 操作不需要驱动实际引脚，毫秒延时则交给 BK RTOS。
 */
static uint8_t u8g2_gpio_delay_callback(u8x8_t *u8x8, uint8_t message, uint8_t arg_int, void *arg_ptr)
{
    (void)u8x8;
    (void)arg_ptr;

    switch (message) {
    case U8X8_MSG_GPIO_AND_DELAY_INIT:
        return 1;
    case U8X8_MSG_DELAY_MILLI:
        rtos_delay_milliseconds(arg_int);
        return 1;
    case U8X8_MSG_DELAY_10MICRO:
    case U8X8_MSG_DELAY_100NANO:
    case U8X8_MSG_DELAY_NANO:
    case U8X8_MSG_DELAY_I2C:
        return 1;
    default:
        /* 复位脚设为 U8X8_PIN_NONE，无需 GPIO 操作。 */
        return 1;
    }
}

/* 初始化 BK7258 I2C1 和 U8g2 显示控制器；错误码由调用者向主程序报告。 */
static bk_err_t oled_init(void)
{
    const i2c_config_t config = {
        .baud_rate = I2C_BAUD_RATE_100KHZ,
        .addr_mode = I2C_ADDR_MODE_7BIT,
        .slave_addr = 0,
    };

    bk_err_t ret = bk_i2c_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "I2C driver init failed: %d\r\n", ret);
        return ret;
    }

    ret = bk_i2c_init(I2C_ID_1, &config);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "I2C1 init failed: %d\r\n", ret);
        return ret;
    }
    //U8g2 地址是 8 位左移格式：0x78 对应 BK I2C 使用的 7 位地址 
    //如果模块确认是 SH1106、128×64、I2C 地址仍为 0x3C，基本只需要在 menu_draw.c 把初始化函数改为,0x3C,u8g2_Setup_sh1106_i2c_128x64_noname_f(...)
    u8g2_Setup_ssd1306_i2c_128x64_noname_f(&s_u8g2, U8G2_R0, u8g2_i2c_byte_callback, u8g2_gpio_delay_callback);
    
    u8g2_SetI2CAddress(&s_u8g2, 0x78);//U8g2 地址是 8 位左移格式：0x78 对应 BK I2C 使用的 7 位地址 0x3C

    s_i2c_transfer_error = BK_OK;
    u8g2_InitDisplay(&s_u8g2);
    if (s_i2c_transfer_error != BK_OK) {//初始化显示器失败，可能是 I2C 总线忙或 OLED 未上电
        return s_i2c_transfer_error;
    }

    u8g2_SetPowerSave(&s_u8g2, 0);//退出省电模式，OLED 开始显示
    if (s_i2c_transfer_error != BK_OK) {//设置省电模式失败，可能是 I2C 总线忙或 OLED 未上电
        return s_i2c_transfer_error;
    }

    u8g2_SetFont(&s_u8g2, u8g2_font_6x10_tf);//设置默认字体，后续绘图可随时切换字体
    return BK_OK;
}

//按当前层的选中索引取出菜单项；菜单为空时返回 NULL
static const menu_item_t *menu_current_item(void)
{
    if (s_menu_count[s_menu_depth] == 0) {//当前层没有菜单项，可能是空子菜单或根菜单为空
        return NULL;
    }
    return &s_menu_stack[s_menu_depth][s_selection[s_menu_depth]];//返回当前层选中索引对应的菜单项
}

//配置两颗低电平按键为内部上拉输入；GPIO16/17 原先映射为 LCD 功能
static bk_err_t menu_gpio_init(void)
{
    bk_err_t ret = bk_gpio_driver_init();//初始化 GPIO 驱动，后续解除 GPIO16/17 的 LCD 功能映射
    if (ret != BK_OK) {
        BK_LOGE(TAG, "GPIO driver init failed: %d\r\n", ret);
        return ret;
    }

    const gpio_id_t key_pins[] = {GPIO_17, GPIO_16};//按键 GPIO，GPIO17 上键，GPIO16 下键
    const gpio_config_t key_config = {//配置为上拉输入，GPIO16/17 原先映射为 LCD 功能
        .io_mode = GPIO_INPUT_ENABLE,
        .pull_mode = GPIO_PULL_UP_EN,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };

    for (uint32_t i = 0; i < sizeof(key_pins) / sizeof(key_pins[0]); i++) {//解除 GPIO16/17 的 LCD 功能映射，并配置为上拉输入
        ret = gpio_dev_unmap(key_pins[i]);
        if (ret != BK_OK) {
            BK_LOGE(TAG, "Unmap key GPIO %d failed: %d\r\n", key_pins[i], ret);
            return ret;
        }

        ret = bk_gpio_set_config(key_pins[i], &key_config);//配置按键 GPIO
        if (ret != BK_OK) {
            BK_LOGE(TAG, "Configure key GPIO %d failed: %d\r\n", key_pins[i], ret);
            return ret;
        }
    }

    return BK_OK;
}

/*
 * 根据当前菜单层级、选中索引或详情项更新整帧显存并发送到 OLED。
 * U8g2 的绘图原点在左上角，但 DrawUTF8 的 Y 参数表示文字基线。
 */
static bk_err_t menu_render(void)
{
    u8g2_ClearBuffer(&s_u8g2);//清空显存，准备绘制新一帧内容
    u8g2_SetDrawColor(&s_u8g2, 1);//设置绘图颜色为 1，黑色像素点会被点亮

    if (s_detail_item != NULL) {
        u8g2_SetFont(&s_u8g2, u8g2_font_wqy12_t_gb2312);//中文字体，支持 UTF-8 编码
        u8g2_DrawUTF8(&s_u8g2, 0, 12, "项目详情");
        u8g2_DrawHLine(&s_u8g2, 0, 15, 128);

        u8g2_SetFont(&s_u8g2, u8g2_font_9x15_tf);
        u8g2_DrawUTF8(&s_u8g2, 0, 30, s_detail_item->label);
        if (s_detail_item->description != NULL) {
            u8g2_SetFont(&s_u8g2, u8g2_font_6x10_tf);
            // 详情字符串中的 \n 指定换行，较小字体可让每行都留在 128 像素宽度内
            u8g2_DrawUTF8Lines(&s_u8g2, 0, 40, 128, 10, s_detail_item->description);//每行高度 10 像素
        }
        u8g2_SetFont(&s_u8g2, u8g2_font_6x10_tf);
        u8g2_DrawUTF8(&s_u8g2, 0, 61, "Hold UP to return");
    } 

    else 
    {
        u8g2_SetFont(&s_u8g2, u8g2_font_wqy12_t_gb2312);
        u8g2_DrawUTF8(&s_u8g2, 0, 12, s_title_stack[s_menu_depth]);
        u8g2_DrawHLine(&s_u8g2, 0, 15, 128);

        //选中项超过可视行数时滚动窗口，使选中项始终留在屏幕内
        uint8_t first = 0;
        if (s_selection[s_menu_depth] >= 4) {
            first = s_selection[s_menu_depth] - 4 + 1;
        }

        u8g2_SetFont(&s_u8g2, u8g2_font_9x15_tf);//设置字体为 9x15，显示 4 行菜单项
        for (uint8_t row = 0; row < 4; row++) {
            uint8_t index = first + row;
            if (index >= s_menu_count[s_menu_depth]) {
                break;
            }

            //第一行基线 Y=27，每行相隔 15 像素：27、39、51、63
            uint8_t baseline = 27 + row * 12;
            if (index == s_selection[s_menu_depth]) {
                //选中箭头从 X=0 开始，被选中的项目名让开箭头的位置
                u8g2_DrawUTF8(&s_u8g2, 0, baseline, ">");
                u8g2_DrawUTF8(&s_u8g2, 12, baseline, s_menu_stack[s_menu_depth][index].label);
            } else {
                //没有箭头时项目名从 X=0 开始
                u8g2_DrawUTF8(&s_u8g2, 12, baseline, s_menu_stack[s_menu_depth][index].label);
            }
        }
    }

    s_i2c_transfer_error = BK_OK;
    u8g2_SendBuffer(&s_u8g2);
    return s_i2c_transfer_error;
}

//初始化按键 GPIO 和 OLED，在屏幕上绘制根菜单
bk_err_t menu_draw_init(void)
{
    bk_err_t ret = menu_gpio_init();
    if (ret != BK_OK) {
        return ret;
    }

    ret = oled_init();
    if (ret != BK_OK) {
        return ret;
    }

    s_menu_depth = 0;
    s_menu_stack[0] = s_root_items;
    s_menu_count[0] = sizeof(s_root_items) / sizeof(s_root_items[0]);
    s_selection[0] = 0;
    s_title_stack[0] = "主菜单";

    ret = menu_render();
    if (ret == BK_OK) {
        BK_LOGI(TAG, "OLED menu ready: I2C1 P0=SCL, P1=SDA\r\n");
    }
    return ret;
}

/*
 * 将 key_scan 模块产生的按键事件转换为菜单导航操作。
 * 短按移动选中项，长按 DOWN 进入，长按 UP 返回或关闭详情页。
 */
bk_err_t menu_draw_handle_key_event(key_scan_event_t event)
{
    if (s_detail_item != NULL) {
        if (event & KEY_EVENT_UP_LONG) {
            s_detail_item = NULL;
            return menu_render();
        }
        return BK_OK;
    }

    if (event & KEY_EVENT_UP_LONG) {
        if (s_menu_depth > 0) {
            s_menu_depth--;
            return menu_render();
        }
        return BK_OK;
    }

    if (event & KEY_EVENT_DOWN_LONG) {
        const menu_item_t *selected = menu_current_item();
        if (selected == NULL) {
            return BK_OK;
        }

        if (selected->children != NULL && selected->child_count > 0 &&
            s_menu_depth < 2) {
            s_menu_depth++;
            s_menu_stack[s_menu_depth] = selected->children;
            s_menu_count[s_menu_depth] = selected->child_count;
            s_selection[s_menu_depth] = 0;
            s_title_stack[s_menu_depth] = selected->label;
        } else {
            s_detail_item = selected;
        }
        return menu_render();
    }

    if (event & KEY_EVENT_UP_SHORT) {
        if (s_selection[s_menu_depth] == 0) {
            s_selection[s_menu_depth] = s_menu_count[s_menu_depth] - 1;
        } else {
            s_selection[s_menu_depth]--;
        }
        return menu_render();
    }

    if (event & KEY_EVENT_DOWN_SHORT) {
        s_selection[s_menu_depth]++;
        if (s_selection[s_menu_depth] >= s_menu_count[s_menu_depth]) {
            s_selection[s_menu_depth] = 0;
        }
        return menu_render();
    }

    return BK_OK;
}
