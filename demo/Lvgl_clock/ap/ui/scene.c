// SPDX-License-Identifier: MIT
/* 海岸场景控件：把 shore_art() 生成的 RGB565 纹理用 lv_img 绘制出来
 * 已从 LVGL 9.4 (lv_image_dsc_t / lv_draw_image) 适配到 LVGL 8.3 (lv_img_dsc_t / lv_draw_img) */
#include "internal.h"
#include <stdlib.h>

#ifndef SHORE_ART_PIXELS
#define SHORE_ART_PIXELS 42000
#endif
#if SHORE_ART_PIXELS < 1
#error "SHORE_ART_PIXELS must be positive"
#endif

struct shore_scene {
    lv_obj_t *obj;
    lv_img_dsc_t image;
    int scale, minute, height, bay;
    unsigned phase;
    bool round, whole;
    shore_motion_t motion;
};

static void invalidate_motion(shore_scene_t *s, const shore_motion_t *old, unsigned previous)
{
    lv_area_t obj;
    lv_obj_get_coords(s->obj, &obj);
    int k = s->scale;
    for (int i = 0; i < MOTION_COUNT; ++i) {
        if (i == GULLS && previous / 3 == s->phase / 3 && previous / 4 == s->phase / 4)
            continue;
        if (i == BOAT && previous / 3 == s->phase / 3 && previous / 5 == s->phase / 5)
            continue;
        lv_area_t a = old->box[i], b = s->motion.box[i];
        if (a.x1 > a.x2)
            a = b;
        else if (b.x1 <= b.x2) {
            a.x1 = smin(a.x1, b.x1);
            a.y1 = smin(a.y1, b.y1);
            a.x2 = smax(a.x2, b.x2);
            a.y2 = smax(a.y2, b.y2);
        }
        if (a.x1 > a.x2)
            continue;
        if (i != WATER)
            a.y2 = smin(a.y2, s->motion.box[WATER].y1 - 1);
        int pad = k == 1 ? 0 : k;
        lv_area_t r = {smax(obj.x1, obj.x1 + a.x1 * k - pad),
                       smax(obj.y1, obj.y1 + a.y1 * k - pad),
                       smin(obj.x2, obj.x1 + (a.x2 + 1) * k - 1 + pad),
                       smin(obj.y2, obj.y1 + (a.y2 + 1) * k - 1 + pad)};
        if (a.y1 <= a.y2 && r.x1 <= r.x2 && r.y1 <= r.y2)
            lv_obj_invalidate_area(s->obj, &r);
    }
}

static void redraw(shore_scene_t *s, bool animate, unsigned previous)
{
    lv_img_dsc_t *im = &s->image;
    if (im->data) {
        shore_motion_t old = s->motion;
        shore_art((uint16_t *)im->data, im->header.w, im->header.h, s->minute, s->height, s->bay,
                  s->phase, s->round, &s->motion);
        if (animate && !s->whole && previous / 6 == s->phase / 6) {
            invalidate_motion(s, &old, previous);
            return;
        }
    }
    lv_obj_invalidate(s->obj);
}

static void scene_event(lv_event_t *e)
{
    shore_scene_t *s = lv_event_get_user_data(e);
    lv_img_dsc_t *im = &s->image;
    switch (lv_event_get_code(e)) {
    case LV_EVENT_DELETE:
        free((void *)im->data);
        free(s);
        break;
    case LV_EVENT_SIZE_CHANGED: {
        int w = lv_obj_get_width(s->obj), h = lv_obj_get_height(s->obj);
        if (w < 1 || h < 1)
            return;
        int k = 1, sw = w, sh = h;
        while ((uint64_t)sw * sh > SHORE_ART_PIXELS) {
            ++k;
            sw = (w + k - 1) / k;
            sh = (h + k - 1) / k;
        }
        if (im->data && im->header.w == sw && im->header.h == sh && s->scale == k)
            break;
        free((void *)im->data);
        uint8_t *pixels = NULL;
        for (; k <= smax(w, h); k++) {
            sw = (w + k - 1) / k;
            sh = (h + k - 1) / k;
            pixels = malloc((size_t)sw * sh * 2);
            if (pixels || sw < 64 || sh < 32)
                break;
        }
        if (!pixels) {
            im->data = NULL;
            im->data_size = 0;
            break;
        }
        im->header.cf = LV_IMG_CF_TRUE_COLOR;
        im->header.always_zero = 0;
        im->header.reserved = 0;
        im->header.w = sw;
        im->header.h = sh;
        im->data_size = (uint32_t)(sw * sh * 2);
        im->data = pixels;
        s->scale = k;
        redraw(s, false, 0);
        break;
    }
    case LV_EVENT_DRAW_MAIN: {
        paint_t p = shore_paint(e);
        if (!im->data) {
            shore_box(p, 0, 0, p.w, p.h, 0, 0x384e71, 255);
            break;
        }
        lv_draw_img_dsc_t d;
        lv_draw_img_dsc_init(&d);
        d.zoom = (uint16_t)(s->scale * 256);
        d.angle = 0;
        d.antialias = 0;
        d.pivot.x = 0;
        d.pivot.y = 0;
        lv_area_t a = {p.x, p.y, p.x + im->header.w - 1, p.y + im->header.h - 1};
        lv_draw_img(p.draw_ctx, &d, &a, im);
        break;
    }
    default:
        break;
    }
}

shore_scene_t *shore_scene_create(lv_obj_t *parent)
{
    shore_scene_t *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->minute = 1062;
    s->obj = shore_base(parent);
    if (!s->obj) {
        free(s);
        return NULL;
    }
    lv_obj_clear_flag(s->obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s->obj, scene_event, LV_EVENT_ALL, s);
    return s;
}

lv_obj_t *shore_scene_object(shore_scene_t *s)
{
    return s->obj;
}

uint32_t shore_scene_bytes(const shore_scene_t *s)
{
    return s->image.data ? s->image.data_size : 0;
}

void shore_scene_round(shore_scene_t *s, bool round)
{
    if (s->round != round) {
        s->round = round;
        redraw(s, false, 0);
    }
}

void shore_scene_set(shore_scene_t *s, unsigned minute, unsigned height, unsigned bay,
                     unsigned phase)
{
    int m = minute % 1440, b = bay % 3, h = height > 1000 ? 1000 : (int)height;
    bool animate = s->minute == m && s->height == h && s->bay == b;
    unsigned previous = s->phase;
    if (animate && previous == phase)
        return;
    s->minute = m;
    s->height = h;
    s->bay = b;
    s->phase = phase;
    redraw(s, animate, previous);
}

void shore_scene_set_partial(shore_scene_t *s, bool enabled)
{
    s->whole = !enabled;
}
