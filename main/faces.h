#pragma once
#include "config.h"
#include "sync.h"
#include "net.h"

// Draws the right screen for the current settings and state, and sends it to the panel.
void faces_render(const config_t *c, const app_state_t *s, const net_info_t *n, int bat_pct);
// 0.5.0: a line the bottom bar shows instead of its usual words (light on dark), such as when the dashboard
// is open while the device sleeps between refreshes, or the battery is low. NULL or "" for none.
void faces_notice(const char *text);
