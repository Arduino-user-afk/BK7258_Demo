// SPDX-License-Identifier: MIT
#include "internal.h"

bool shore_palette_valid(const shore_palette_t *p)
{
    return p && ((p->panel | p->text | p->accent | p->marker) & 0xff000000u) == 0;
}

static uint32_t mix(uint32_t a, uint32_t b, unsigned amount)
{
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        unsigned v = (a >> shift) & 255, w = (b >> shift) & 255;
        result |= ((v * (100 - amount) + w * amount + 50) / 100) << shift;
    }
    return result;
}

bool shore_skin_set(shore_skin_t *s, lv_obj_t *obj, shore_theme_t theme, const shore_palette_t *p)
{
    if (p && !shore_palette_valid(p))
        return false;
    s->active = p != NULL;
    if (p) {
        s->colors = (shore_colors_t){.panel = p->panel,
                                     .text = p->text,
                                     .secondary = mix(p->panel, p->text, 74),
                                     .line = p->accent,
                                     .falling = p->marker,
                                     .marker = p->marker,
                                     .control = mix(p->panel, p->text, 10)};
    }
    lv_obj_set_style_bg_color(obj, lv_color_hex(shore_skin_colors(s, theme)->panel), 0);
    lv_obj_invalidate(obj);
    return true;
}
