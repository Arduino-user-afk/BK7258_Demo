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

/* 硬件与菜单配置：地址宏是 7 位地址，U8g2 内部使用左移一位后的格式。 */
#define TAG                     "u8g2_menu"
#define OLED_I2C_ID             I2C_ID_1
#define OLED_I2C_ADDRESS_7BIT   0x3C
#define OLED_I2C_ADDRESS_U8G2   (OLED_I2C_ADDRESS_7BIT << 1)
#define OLED_I2C_TIMEOUT_MS     100
#define U8G2_I2C_BUFFER_SIZE    64
#define MENU_VISIBLE_ROWS       4
#define MENU_MAX_DEPTH          2

/*
 * 菜单当前使用的字体。更换字体时只改此宏；中文字体还需将绘制函数
 * 保持为 u8g2_DrawUTF8，并确认所选字库包含要显示的汉字。
 */
#define MENU_FONT               u8g2_font_6x10_tf

/* OLED 为 128x64；文本坐标中的 Y 是字形基线，不是字形顶边。 */
#define OLED_WIDTH              128
#define MENU_TITLE_X            0
#define MENU_TITLE_BASELINE_Y   10
#define MENU_DIVIDER_Y          13
#define MENU_FIRST_ROW_Y        25
#define MENU_ROW_SPACING        11
#define MENU_MARKER_X           0
#define MENU_TEXT_X             12
#define DETAIL_ITEM_BASELINE_Y  30
#define DETAIL_DESC_BASELINE_Y  44
#define DETAIL_HINT_BASELINE_Y  61

typedef struct menu_item menu_item_t;

/* 每个菜单节点可以有子节点；children 为 NULL 的节点是可查看的叶子项。 */
struct menu_item {
    const char *label;                  /* 菜单中显示的名称，字符串按 UTF-8 编码。 */
    const menu_item_t *children;        /* 子菜单数组；NULL 表示没有下一级菜单。 */
    uint8_t child_count;                /* 子菜单项目数，用于循环移动和边界检查。 */
    const char *description;            /* 叶子项目详情页的说明；可为 NULL。 */
};

/* 叶子项目：长按下键后进入详情页。 */
static const menu_item_t s_mode_items[] = {
    {"Normal", NULL, 0, "Normal display mode"},
    {"Inverse", NULL, 0, "Inverse display mode"},
};

static const menu_item_t s_contrast_items[] = {
    {"Low", NULL, 0, "Low contrast selected"},
    {"Medium", NULL, 0, "Medium contrast selected"},
    {"High", NULL, 0, "High contrast selected"},
};

/* 设置页中的定时器选项。 */
static const menu_item_t s_sleep_items[] = {
    {"Off", NULL, 0, "Sleep timer disabled"},
    {"1 minute", NULL, 0, "Sleep after 1 minute"},
    {"5 minutes", NULL, 0, "Sleep after 5 minutes"},
};

/* 根菜单的第一级子菜单。 */
static const menu_item_t s_display_items[] = {
    {"Mode", s_mode_items, sizeof(s_mode_items) / sizeof(s_mode_items[0]), NULL},
    {"Contrast", s_contrast_items, sizeof(s_contrast_items) / sizeof(s_contrast_items[0]), NULL},
    {"Backlight", NULL, 0, "Backlight setting selected"},
};

/* 根菜单的第一级子菜单。 */
static const menu_item_t s_settings_items[] = {
    {"Sleep timer", s_sleep_items, sizeof(s_sleep_items) / sizeof(s_sleep_items[0]), NULL},
    {"Language", NULL, 0, "Language setting selected"},
    {"Reset", NULL, 0, "Reset option selected"},
};

/* 根菜单的第一级子菜单。 */
static const menu_item_t s_info_items[] = {
    {"Model", NULL, 0, "BK7258 development board"},
    {"Firmware", NULL, 0, "U8g2 menu demo"},
};

/* 根菜单的第一级子菜单。 */
static const menu_item_t s_about_items[] = {
    {"U8g2", NULL, 0, "Universal graphics library"},
    {"Controls", NULL, 0, "GPIO17 up, GPIO16 down"},
};

/* 菜单树根节点。菜单深度最大为两层子菜单，详情页不计入菜单深度。 */
static const menu_item_t s_root_items[] = {
    {"Display", s_display_items, sizeof(s_display_items) / sizeof(s_display_items[0]), NULL},
    {"Settings", s_settings_items, sizeof(s_settings_items) / sizeof(s_settings_items[0]), NULL},
    {"Device info", s_info_items, sizeof(s_info_items) / sizeof(s_info_items[0]), NULL},
    {"About", s_about_items, sizeof(s_about_items) / sizeof(s_about_items[0]), NULL},
};

static u8g2_t s_u8g2;                                  /* U8g2 显示状态与全屏显存。 */
static uint8_t s_i2c_tx_buffer[U8G2_I2C_BUFFER_SIZE];  /* 暂存一次 U8g2 I2C 传输的字节。 */
static uint8_t s_i2c_tx_length;                        /* 当前暂存包已写入的字节数。 */
static bk_err_t s_i2c_transfer_error = BK_OK;          /* 最近一次 U8g2 传输错误，供上层检查。 */
static uint8_t s_menu_depth;                           /* 当前菜单层级：0 为根菜单。 */
static const menu_item_t *s_menu_stack[MENU_MAX_DEPTH + 1]; /* 各层菜单数组的地址。 */
static uint8_t s_menu_count[MENU_MAX_DEPTH + 1];       /* 各层菜单项目数量。 */
static uint8_t s_selection[MENU_MAX_DEPTH + 1];        /* 各层各自记住的选中项目索引。 */
static const char *s_title_stack[MENU_MAX_DEPTH + 1];  /* 各层标题，用于返回时恢复标题。 */
static const menu_item_t *s_detail_item;               /* 非 NULL 表示当前显示叶子项详情。 */

static uint8_t u8g2_i2c_byte_callback(u8x8_t *u8x8, uint8_t message,
                                      uint8_t arg_int, void *arg_ptr)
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
        s_i2c_transfer_error = bk_i2c_master_write(
            OLED_I2C_ID, u8x8_GetI2CAddress(u8x8) >> 1, s_i2c_tx_buffer,
            s_i2c_tx_length, OLED_I2C_TIMEOUT_MS);
        if (s_i2c_transfer_error == BK_OK &&
            !bk_i2c_get_busstate(OLED_I2C_ID)) {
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

static uint8_t u8g2_gpio_delay_callback(u8x8_t *u8x8, uint8_t message,
                                        uint8_t arg_int, void *arg_ptr)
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

    ret = bk_i2c_init(OLED_I2C_ID, &config);
    if (ret != BK_OK) {
        BK_LOGE(TAG, "I2C1 init failed: %d\r\n", ret);
        return ret;
    }
    u8g2_Setup_ssd1306_i2c_128x64_noname_f(
        &s_u8g2, U8G2_R0, u8g2_i2c_byte_callback, u8g2_gpio_delay_callback);
    /* U8g2 expects the 8-bit shifted address; BK I2C API below uses 7-bit 0x3C. */
    u8g2_SetI2CAddress(&s_u8g2, OLED_I2C_ADDRESS_U8G2);

    s_i2c_transfer_error = BK_OK;
    u8g2_InitDisplay(&s_u8g2);
    if (s_i2c_transfer_error != BK_OK) {
        return s_i2c_transfer_error;
    }

    u8g2_SetPowerSave(&s_u8g2, 0);
    if (s_i2c_transfer_error != BK_OK) {
        return s_i2c_transfer_error;
    }

    u8g2_SetFont(&s_u8g2, u8g2_font_6x10_tf);
    return BK_OK;
}

static const menu_item_t *menu_current_item(void)
{
    if (s_menu_count[s_menu_depth] == 0) {
        return NULL;
    }
    return &s_menu_stack[s_menu_depth][s_selection[s_menu_depth]];
}

static bk_err_t menu_gpio_init(void)
{
    bk_err_t ret = bk_gpio_driver_init();
    if (ret != BK_OK) {
        BK_LOGE(TAG, "GPIO driver init failed: %d\r\n", ret);
        return ret;
    }

    const gpio_id_t key_pins[] = {KEY_UP_GPIO, KEY_DOWN_GPIO};
    const gpio_config_t key_config = {
        .io_mode = GPIO_INPUT_ENABLE,
        .pull_mode = GPIO_PULL_UP_EN,
        .func_mode = GPIO_SECOND_FUNC_DISABLE,
    };

    for (uint32_t i = 0; i < sizeof(key_pins) / sizeof(key_pins[0]); i++) {
        ret = gpio_dev_unmap(key_pins[i]);
        if (ret != BK_OK) {
            BK_LOGE(TAG, "Unmap key GPIO %d failed: %d\r\n", key_pins[i], ret);
            return ret;
        }

        ret = bk_gpio_set_config(key_pins[i], &key_config);
        if (ret != BK_OK) {
            BK_LOGE(TAG, "Configure key GPIO %d failed: %d\r\n", key_pins[i], ret);
            return ret;
        }
    }

    return BK_OK;
}

static bk_err_t menu_render(void)
{
    u8g2_ClearBuffer(&s_u8g2);
    u8g2_SetDrawColor(&s_u8g2, 1);
    u8g2_SetFont(&s_u8g2, u8g2_font_6x10_tf);

    if (s_detail_item != NULL) {
        u8g2_DrawStr(&s_u8g2, 0, 10, "Item details");
        u8g2_DrawHLine(&s_u8g2, 0, 13, 128);
        u8g2_DrawStr(&s_u8g2, 0, 30, s_detail_item->label);
        if (s_detail_item->description != NULL) {
            u8g2_DrawStr(&s_u8g2, 0, 44, s_detail_item->description);
        }
        u8g2_DrawStr(&s_u8g2, 0, 61, "Hold UP to return");
    } else {
        u8g2_DrawStr(&s_u8g2, 0, 10, s_title_stack[s_menu_depth]);
        u8g2_DrawHLine(&s_u8g2, 0, 13, 128);

        uint8_t first = 0;
        if (s_selection[s_menu_depth] >= MENU_VISIBLE_ROWS) {
            first = s_selection[s_menu_depth] - MENU_VISIBLE_ROWS + 1;
        }

        for (uint8_t row = 0; row < MENU_VISIBLE_ROWS; row++) {
            uint8_t index = first + row;
            if (index >= s_menu_count[s_menu_depth]) {
                break;
            }

            uint8_t baseline = 25 + row * 11;
            if (index == s_selection[s_menu_depth]) {
                u8g2_DrawStr(&s_u8g2, 0, baseline, ">");
                u8g2_DrawStr(&s_u8g2, 12, baseline,
                             s_menu_stack[s_menu_depth][index].label);
            } else {
                u8g2_DrawStr(&s_u8g2, 12, baseline,
                             s_menu_stack[s_menu_depth][index].label);
            }
        }
    }

    s_i2c_transfer_error = BK_OK;
    u8g2_SendBuffer(&s_u8g2);
    return s_i2c_transfer_error;
}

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
    s_title_stack[0] = "Main menu";

    ret = menu_render();
    if (ret == BK_OK) {
        BK_LOGI(TAG, "OLED menu ready: I2C1 P0=SCL, P1=SDA\r\n");
    }
    return ret;
}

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
            s_menu_depth < MENU_MAX_DEPTH) {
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
