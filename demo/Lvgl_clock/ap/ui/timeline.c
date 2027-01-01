// SPDX-License-Identifier: MIT
/* 潮汐曲线控件（LVGL 8.3 移植版，去掉触摸拖动逻辑） */
#include "internal.h"
#include <stdlib.h>

struct shore_timeline {
    shore_skin_t skin;
    lv_obj_t *obj;
    uint16_t sample[97];
    unsigned count, cursor;
    uint32_t line, marker;
    shore_theme_t theme;
    bool opaque;
    bool ticks;
};

static int inset(int w)
{
    return bound(w / 27, 9, 28);
}

static int value(const shore_timeline_t *t, int x, int w)
{
    int f = x * (t->count - 1), i = f / w;
    if (i >= (int)t->count - 1)
        return t->sample[t->count - 1];
    return (t->sample[i] * (w - f % w) + t->sample[i + 1] * (f % w)) / w;
}

static void chart(shore_timeline_t *t, paint_t p)
{
    const shore_colors_t *cset = shore_skin_colors(&t->skin, t->theme);
    uint32_t grid = cset->secondary;
    int margin = inset(p.w), w = p.w - 2 * margin - 1;
    int font = bound(p.w / 24, 12, 22), thick = bound(w / 155 + 1, 2, 5);
    int r = bound(w / 75, p.h < 36 ? 2 : 4, 10);
    int top = p.h < 19 ? 3 : r + 3;
    int bottom = p.h - (t->ticks ? font + font / 2 : top);
    int h = bottom - top;
    if (w < 30 || h < 5)
        return;
    int cursor = (t->cursor * w + 500) / 1000, cy = bottom - h * value(t, cursor, w) / 1000;
    const char *hours[] = {"00", "06", "12", "18", "24"};
    for (int i = 0; i <= 4; i++) {
        if (p.w < 145 && i % 2)
            continue;
        int x = margin + w * i / 4;
        if (t->ticks)
            shore_label(p, x, p.h - font / 2 - 1, font, 0, grid, hours[i]);
        shore_box(p, x, top, 1, h, 0, grid, 52);
    }
    shore_box(p, margin, bottom, w, 1, 0, grid, 62);
    int n = smin(w / 3, 96);
    uint32_t muted =
        lv_color_to32(lv_color_mix(lv_color_hex(t->line), lv_color_hex(cset->panel), 166));
    int last = bottom - h * value(t, 0, w) / 1000;
    for (int i = 1; i <= n; i++) {
        int x = i * w / n, y = bottom - h * value(t, x, w) / 1000;
        int prev = (i - 1) * w / n;
        shore_box(p, margin + x, y, 1, bottom - y, 0, t->line, x <= cursor ? 72 : 30);
        shore_stroke(p, margin + prev, last, margin + x, y, thick, x <= cursor ? t->line : muted,
                     255);
        last = y;
    }
    for (unsigned i = 1; i + 1 < t->count; i++) {
        int a = t->sample[i - 1], b = t->sample[i], c = t->sample[i + 1];
        if (!((a < b && b >= c) || (a > b && b <= c)))
            continue;
        int x = w * i / (t->count - 1);
        if (abs(x - cursor) < r * 3)
            continue;
        int y = bottom - h * b / 1000;
        shore_disc(p, margin + x, y, thick + 1, cset->panel, 255);
        shore_disc(p, margin + x, y, thick, t->line, 255);
    }
    int cx = margin + cursor;
    shore_box(p, cx, top, thick > 3 ? 2 : 1, h + 1, 0, t->marker, 210);
    shore_disc(p, cx, cy, r + 3, t->marker, 80);
    shore_disc(p, cx, cy, r + 1, cset->panel, 255);
    shore_disc(p, cx, cy, r, t->marker, 255);
    shore_disc(p, cx, cy, r / 2, PAPER, 255);
}

static void timeline_event(lv_event_t *e)
{
    shore_timeline_t *t = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DELETE) {
        free(t);
        return;
    }
    if (code == LV_EVENT_DRAW_MAIN) {
        chart(t, shore_paint(e));
    }
}

shore_timeline_t *shore_timeline_create(lv_obj_t *parent)
{
    shore_timeline_t *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    t->count = 2;
    t->theme = SHORE_DEEP;
    t->ticks = true;
    t->line = SURF;
    t->marker = SUN;
    t->obj = shore_base(parent);
    if (!t->obj) {
        free(t);
        return NULL;
    }
    lv_obj_add_event_cb(t->obj, timeline_event, LV_EVENT_ALL, t);
    return t;
}

lv_obj_t *shore_timeline_object(shore_timeline_t *t)
{
    return t->obj;
}

bool shore_timeline_data(shore_timeline_t *t, const uint16_t *v, unsigned n)
{
    if (!v || n < 2 || n > 97)
        return false;
    for (unsigned i = 0; i < n; i++)
        t->sample[i] = smin(v[i], 1000);
    t->count = n;
    lv_obj_invalidate(t->obj);
    return true;
}

void shore_timeline_seek(shore_timeline_t *t, unsigned cursor)
{
    if (cursor > 1000)
        cursor = 1000;
    if (cursor != t->cursor) {
        t->cursor = cursor;
        lv_obj_invalidate(t->obj);
    }
}

unsigned shore_timeline_cursor(const shore_timeline_t *t)
{
    return t->cursor;
}

void shore_timeline_ticks(shore_timeline_t *t, bool show)
{
    t->ticks = show;
    lv_obj_invalidate(t->obj);
}

void shore_timeline_theme(shore_timeline_t *t, shore_theme_t theme)
{
    t->theme = theme;
    t->opaque = true;
    const shore_colors_t *current = shore_skin_colors(&t->skin, theme);
    lv_obj_set_style_bg_color(t->obj, lv_color_hex(current->panel), 0);
    lv_obj_set_style_bg_opa(t->obj, LV_OPA_COVER, 0);
    shore_timeline_colors(t, current->line, current->marker);
}

void shore_timeline_colors(shore_timeline_t *t, uint32_t line, uint32_t cursor)
{
    t->line = line;
    t->marker = cursor;
    lv_obj_invalidate(t->obj);
}

bool shore_timeline_palette(shore_timeline_t *t, const shore_palette_t *p)
{
    if (!t || !shore_skin_set(&t->skin, t->obj, t->theme, p))
        return false;
    const shore_colors_t *c = shore_skin_colors(&t->skin, t->theme);
    lv_obj_set_style_bg_opa(t->obj, p || t->opaque ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    shore_timeline_colors(t, c->line, c->marker);
    return true;
}
