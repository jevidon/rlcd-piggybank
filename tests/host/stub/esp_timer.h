#pragma once
#include <stdint.h>
// Microseconds since start. On the host: a real clock plus host_clock_skip_us, which tests move forward.
int64_t esp_timer_get_time(void);
extern int64_t host_clock_skip_us;
