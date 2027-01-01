// SPDX-License-Identifier: MIT
/* ShoreUI 绘制辅助函数，已从 LVGL 9.4 API 适配到 SDK 的 LVGL 8.3 */
#include "internal.h"

const shore_colors_t *shore_colors(shore_theme_t preset)
{
    static const shore_colors_t colors[] = {
        [SHORE_DEEP] = {INK, PAPER, 0xb3c5d6, SURF, 0x9ec6ff, SUN, 0x23435b},
        [SHORE_SAND] = {0xfff6e6, 0x192f3e, 0x4b6171, 0x007365, 0x344e98, 0xce461d, 0x344c62},
        [SHORE_OLED] = {0x000000, 0xffffff, 0xb9c6cd, 0xb7f95b, 0x80ddff, 0xff996e, 0x203239},
    };
    return &colors[(unsigned)preset <= SHORE_OLED ? preset : SHORE_DEEP];
}

LV_FONT_DECLARE(shore_f12);
LV_FONT_DECLARE(shore_f14);
LV_FONT_DECLARE(shore_f16);
LV_FONT_DECLARE(shore_f18);
LV_FONT_DECLARE(shore_f22);
LV_FONT_DECLARE(shore_f26);
LV_FONT_DECLARE(shore_f30);

/* 240x240 方屏只用到 12~30px 字号，未移植更大的字号以节省 Flash */
const lv_font_t *shore_sfont(int size)
{
    static const struct {
        int size;
        const lv_font_t *font;
    } fonts[] = {{12, &shore_f12}, {14, &shore_f14}, {16, &shore_f16}, {18, &shore_f18},
                 {22, &shore_f22}, {26, &shore_f26}, {30, &shore_f30}};
    for (unsigned i = 1; i < sizeof fonts / sizeof *fonts; i++)
        if (size <= (fonts[i - 1].size + fonts[i].size) / 2)
            return fonts[i - 1].font;
    return &shore_f30;
}

lv_obj_t *shore_base(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    if (!o)
        return NULL;
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_set_size(o, lv_pct(100), lv_pct(100));
    return o;
}

paint_t shore_paint(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return (paint_t){lv_event_get_draw_ctx(e), a.x1, a.y1, lv_obj_get_width(o),
                     lv_obj_get_height(o)};
}

int shore_font_width(const lv_font_t *font, const char *s)
{
    lv_point_t sz;
    lv_txt_get_size(&sz, s, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return sz.x;
}

int shore_twidth(int size, const char *s)
{
    return shore_font_width(shore_sfont(size), s);
}

void shore_label(paint_t p, int x, int y, int size, int align, uint32_t color, const char *s)
{
    shore_font_label(p, x, y, shore_sfont(size), align, color, s);
}

void shore_font_label(paint_t p, int x, int y, const lv_font_t *f, int align, uint32_t color,
                      const char *s)
{
    int w = shore_font_width(f, s);
    x += p.x - (align > 0 ? w : align == 0 ? w / 2 : 0);
    y += p.y - f->line_height / 2;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = f;
    d.color = lv_color_hex(color);
    lv_area_t a = {x, y, x + w + 2, y + f->line_height + 1};
    lv_draw_label(p.draw_ctx, &d, &a, s, NULL);
}

void shore_box(paint_t p, int x, int y, int w, int h, int r, uint32_t rgb, int opa)
{
    if (w <= 0 || h <= 0)
        return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(rgb);
    d.bg_opa = opa;
    d.radius = r;
    lv_area_t a = {p.x + x, p.y + y, p.x + x + w - 1, p.y + y + h - 1};
    lv_draw_rect(p.draw_ctx, &d, &a);
}

void shore_stroke(paint_t p, int x, int y, int xx, int yy, int width, uint32_t rgb, int opa)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(rgb);
    d.width = width;
    d.opa = opa;
    lv_point_t p1 = {p.x + x, p.y + y};
    lv_point_t p2 = {p.x + xx, p.y + yy};
    d.round_start = 1;
    d.round_end = 1;
    lv_draw_line(p.draw_ctx, &d, &p1, &p2);
}

void shore_disc(paint_t p, int x, int y, int r, uint32_t rgb, int opa)
{
    shore_box(p, x - r, y - r, 2 * r + 1, 2 * r + 1, LV_RADIUS_CIRCLE, rgb, opa);
}
