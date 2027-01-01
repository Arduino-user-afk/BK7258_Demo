// SPDX-License-Identifier: MIT
/* BK7258 LVGL 8.3 移植版内部头文件（来自 ShoreUI TraceKit/src/internal.h） */
#pragma once
#include "shore_ui.h"

#define INK 0x0b1b2d
#define PAPER 0xf6f7f3
#define SOFT 0x9eafc4
#define SURF 0x54e1ce
#define SUN 0xffae6c

/* 调色板覆盖（与 ShoreUI shore_palette.h 中的类型保持一致） */
typedef struct {
    uint32_t panel, text, accent, marker;
} shore_palette_t;

typedef struct {
    uint32_t panel, text, secondary, line, falling, marker, control;
} shore_colors_t;
const shore_colors_t *shore_colors(shore_theme_t preset);

typedef struct {
    shore_colors_t colors;
    bool active;
} shore_skin_t;
static inline const shore_colors_t *shore_skin_colors(const shore_skin_t *skin, shore_theme_t theme)
{
    return skin->active ? &skin->colors : shore_colors(theme);
}
static inline shore_palette_t shore_skin_copy(const shore_skin_t *skin)
{
    const shore_colors_t *c = &skin->colors;
    return (shore_palette_t){c->panel, c->text, c->line, c->marker};
}
bool shore_skin_set(shore_skin_t *skin, lv_obj_t *obj, shore_theme_t theme,
                    const shore_palette_t *palette);
uint32_t shore_scene_bytes(const shore_scene_t *s);

static inline int smin(int a, int b)
{
    return a < b ? a : b;
}
static inline int smax(int a, int b)
{
    return a > b ? a : b;
}
static inline int bound(int v, int a, int b)
{
    return smax(a, smin(v, b));
}

/* LVGL 8.3 绘制上下文（v9 为 lv_layer_t*） */
typedef struct {
    lv_draw_ctx_t *draw_ctx;
    int x, y, w, h;
} paint_t;

lv_obj_t *shore_base(lv_obj_t *parent);
paint_t shore_paint(lv_event_t *e);
const lv_font_t *shore_sfont(int size);
int shore_twidth(int size, const char *s);
int shore_font_width(const lv_font_t *font, const char *text);
void shore_font_label(paint_t p, int x, int y, const lv_font_t *font, int align, uint32_t color,
                      const char *text);
void shore_label(paint_t p, int x, int y, int size, int align, uint32_t color, const char *s);
void shore_box(paint_t p, int x, int y, int w, int h, int r, uint32_t rgb, int opa);
void shore_stroke(paint_t p, int x, int y, int xx, int yy, int width, uint32_t rgb, int opa);
void shore_disc(paint_t p, int x, int y, int r, uint32_t rgb, int opa);

/* Inclusive texture coordinates of moving elements. Track both footprints
 * when an element moves or disappears. An empty box has x1 > x2. */
enum { WATER, BOAT, GULLS, METEOR, LANDMARK, MOTION_COUNT };
typedef struct {
    lv_area_t box[MOTION_COUNT];
} shore_motion_t;
void shore_art(uint16_t *buf, int w, int h, int minute, int level, int bay, unsigned phase,
               bool round, shore_motion_t *motion);
void shore_scene_round(shore_scene_t *s, bool round);

/* timeline 内部使用的调色板接口 */
bool shore_timeline_palette(shore_timeline_t *t, const shore_palette_t *p);
