#ifndef MENU_DRAW_H
#define MENU_DRAW_H

#include <common/bk_err.h>

#include "key_scan.h"

bk_err_t menu_draw_init(void);
bk_err_t menu_draw_handle_key_event(key_scan_event_t event);

#endif
