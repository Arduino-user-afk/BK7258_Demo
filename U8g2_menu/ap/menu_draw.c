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
#define OLED_I2C_ID I2C_ID_1
#define OLED_I2C_ADDRESS_7BIT 0x3C
#define OLED_I2C_ADDRESS_U8G2  (OLED_I2C_ADDRESS_7BIT << 1)
#define OLED_I2C_TIMEOUT_MS    100
#define U8G2_I2C_BUFFER_SIZE   64
#define MENU_VISIBLE_ROWS      4
#define MENU_MAX_DEPTH         2


typedef struct menu_item {
    const char *label;
    const menu_item_t *children;
    uint8_t child_count;
    const char *description;
} menu_item_t;

static const menu_item_t s_mode_items[] = {
    {"Normal", NULL, 0, "Normal display mode"},
    {"Inverse", NULL, 0, "Inverse display mode"},
};

static const menu_item_t s_contrast_items[] = {
    {"Low", NULL, 0, "Low contrast selected"},
    {"Medium", NULL, 0, "Medium contrast selected"},
    {"High", NULL, 0, "High contrast selected"},
};

static const menu_item_t s_sleep_items[] = {
    {"Off", NULL, 0, "Sleep timer disabled"},
    {"1 minute", NULL, 0, "Sleep after 1 minute"},
    {"5 minutes", NULL, 0, "Sleep after 5 minutes"},
};

static const menu_item_t s_display_items[] = {
    {"Mode", s_mode_items, sizeof(s_mode_items) / sizeof(s_mode_items[0]), NULL},
    {"Contrast", s_contrast_items, sizeof(s_contrast_items) / sizeof(s_contrast_items[0]), NULL},
    {"Backlight", NULL, 0, "Backlight setting selected"},
};

static const menu_item_t s_settings_items[] = {
    {"Sleep timer", s_sleep_items, sizeof(s_sleep_items) / sizeof(s_sleep_items[0]), NULL},
    {"Language", NULL, 0, "Language setting selected"},
    {"Reset", NULL, 0, "Reset option selected"},
};

static const menu_item_t s_info_items[] = {
    {"Model", NULL, 0, "BK7258 development board"},
    {"Firmware", NULL, 0, "U8g2 menu demo"},
};

static const menu_item_t s_about_items[] = {
    {"U8g2", NULL, 0, "Universal graphics library"},
    {"Controls", NULL, 0, "GPIO17 up, GPIO16 down"},
};

static const menu_item_t s_root_items[] = {
    {"Display", s_display_items, sizeof(s_display_items) / sizeof(s_display_items[0]), NULL},
    {"Settings", s_settings_items, sizeof(s_settings_items) / sizeof(s_settings_items[0]), NULL},
    {"Device info", s_info_items, sizeof(s_info_items) / sizeof(s_info_items[0]), NULL},
    {"About", s_about_items, sizeof(s_about_items) / sizeof(s_about_items[0]), NULL},
};

static u8g2_t s_u8g2;
static uint8_t s_i2c_tx_buffer[U8G2_I2C_BUFFER_SIZE];
static uint8_t s_i2c_tx_length;
static bk_err_t s_i2c_transfer_error = BK_OK;
static uint8_t s_menu_depth;
static const menu_item_t *s_menu_stack[MENU_MAX_DEPTH + 1];
static uint8_t s_menu_count[MENU_MAX_DEPTH + 1];
static uint8_t s_selection[MENU_MAX_DEPTH + 1];
static const char *s_title_stack[MENU_MAX_DEPTH + 1];
static const menu_item_t *s_detail_item;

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
