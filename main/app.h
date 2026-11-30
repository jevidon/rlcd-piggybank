#pragma once
#include "config.h"
#include "sync.h"
#include "net.h"
// Ask the display task to redraw.
void ui_request(void);
// Draw this state now, after any drawing in progress (the last picture before a sleep).
void ui_render_state(const config_t *c, const app_state_t *s, const net_info_t *n);
// Battery voltage in millivolts and a rough charge percentage.
void battery_read(int *mv, int *pct);
