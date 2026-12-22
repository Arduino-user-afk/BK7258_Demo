#ifndef KEY_SCAN_H
#define KEY_SCAN_H

#include <common/bk_err.h>

bk_err_t key_scan_init(void);
bk_err_t key_wait_for_interrupt(void);
bk_err_t key_handle_interrupt(void);

#endif