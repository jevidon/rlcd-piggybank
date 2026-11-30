#pragma once
#include <stdio.h>
// The emulator does not restart; it says so.
static inline void esp_restart(void) { fprintf(stderr, "emulator: restart requested (ignored)\n"); }
