// SPDX-License-Identifier: MIT
#pragma once
#include <lvgl.h>
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Use on the LVGL thread or while holding your LVGL port lock.
 * Handles live until the associated lv_obj_t is deleted (also by its parent).
 * All three constructors take an existing non-NULL LVGL parent. */
typedef struct shore_ui shore_ui_t;
typedef struct shore_scene shore_scene_t;
typedef struct shore_timeline shore_timeline_t;

typedef enum { SHORE_RECT, SHORE_ROUND } shore_shape_t;
typedef enum { SHORE_DEEP, SHORE_SAND, SHORE_OLED } shore_theme_t;
typedef enum {
    SHORE_TOGGLE,
    SHORE_FASTER,
    SHORE_PREV,
    SHORE_NEXT,
    SHORE_BAY,
    SHORE_BACK_15,
    SHORE_FORWARD_15,
    SHORE_CHANGE_VIEW,
    SHORE_CHANGE_THEME
} shore_action_t;
typedef struct {
    uint16_t minute; /* 0..1439 */
    uint16_t speed;  /* simulated seconds / second, 1..1800 */
    uint8_t bay;     /* 0..2 */
    bool playing;
    shore_shape_t shape; /* round requires a square LVGL viewport */
    shore_theme_t theme; /* color of the instrument panel */
    bool panorama;       /* fill the display with the seascape and clock */
    bool still;          /* no ambient motion, time and touches still work */
} shore_config_t;
#define SHORE_DEFAULT {1062, 60, 0, true, SHORE_RECT, SHORE_DEEP, false, false}

shore_ui_t *shore_create(lv_obj_t *parent, const shore_config_t *config);
lv_obj_t *shore_object(shore_ui_t *s);
void shore_action(shore_ui_t *s, shore_action_t action);
void shore_set(shore_ui_t *s, shore_config_t config);
/* Enabled by default. Disable to request the whole scene on each animation
 * step, e.g. for comparison with a driver that prefers full-width updates.
 * This setting survives shore_set() and does not change the clock. */
void shore_set_partial(shore_ui_t *s, bool enabled);
/* Optional per-instance touch layout. Reflows compact coasts and aims for
 * 32 logical pixels per control. Default off. Survives shore_set / resize.
 * Changing layout during a press or time edit fails without side effects. */
bool shore_set_large_touch(shore_ui_t *s, bool enabled);
bool shore_large_touch(const shore_ui_t *s);
shore_config_t shore_get(const shore_ui_t *s);
/* Cancel an interrupted touch sequence. No new action on release. */
void shore_cancel_touch(shore_ui_t *s);
/* In playing panorama mode the controls hide after three idle seconds.
 * A tap wakes the controls without also activating the button under it. */
bool shore_controls_visible(const shore_ui_t *s);
/* Current texture storage, excluding LVGL buffers and application state. */
uint32_t shore_texture_bytes(const shore_ui_t *s);

/* Standalone illustration. Height is normalized to 0..1000.
 * phase is an animation frame. No internal timer for this component. */
shore_scene_t *shore_scene_create(lv_obj_t *parent);
lv_obj_t *shore_scene_object(shore_scene_t *s);
void shore_scene_set_partial(shore_scene_t *s, bool enabled);
void shore_scene_set(shore_scene_t *s, unsigned minute, unsigned height, unsigned bay,
                     unsigned phase);

/* Standalone scrubber. Copies 2..97 normalized samples, uniformly spaced.
 * Drag/tap sends LV_EVENT_VALUE_CHANGED from the timeline object.
 * Programmatic changes do not emit events. Cursor range is 0..1000. */
shore_timeline_t *shore_timeline_create(lv_obj_t *parent);
lv_obj_t *shore_timeline_object(shore_timeline_t *t);
bool shore_timeline_data(shore_timeline_t *t, const uint16_t *samples, unsigned count);
void shore_timeline_seek(shore_timeline_t *t, unsigned cursor);
unsigned shore_timeline_cursor(const shore_timeline_t *t);
void shore_timeline_ticks(shore_timeline_t *t, bool show);
/* Presets also set the timeline's background. colors() overrides the line & marker. */
void shore_timeline_theme(shore_timeline_t *t, shore_theme_t theme);
void shore_timeline_colors(shore_timeline_t *t, uint32_t line_rgb, uint32_t cursor_rgb);

/* Fictional, exactly periodic day. These are not tide predictions. */
int shore_level_cm(unsigned minute, unsigned bay);
unsigned shore_extreme(unsigned minute, unsigned bay, int direction);
#ifdef __cplusplus
}
#endif
