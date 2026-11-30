// Stand-in for main/power.c on the computer (the emulator): nothing sleeps, but the dashboard's window,
// "keep awake" and the battery report behave like the device's, so the Device tab can be tried.
// PB_FAKE_BATTERY=1 in the environment adds two days of made-up battery readings falling about 5% a day.
#include "power.h"
#include <stdlib.h>
#include <time.h>

static pw_sample_t s_hist[64];
static int s_nhist = -1;

static bool sleep_mode_now(void)
{
    config_t *c = malloc(sizeof *c);
    if (!c) return false;
    config_snapshot(c);
    bool sm = power_sleep_mode(c);
    free(c);
    return sm;
}

static void fake_history(void)
{
    if (s_nhist >= 0) return;
    s_nhist = 0;
    if (!getenv("PB_FAKE_BATTERY")) return;
    time_t now = time(NULL);
    for (int i = 0; i < 48; i++) {
        pw_sample_t *e = &s_hist[s_nhist++];
        e->t = (uint32_t)(now - (47 - i) * 3600);
        e->pct = (uint8_t)(90 - i * 10 / 48);          // 90% down to 80% over two days
        e->mv = (uint16_t)(3000 + e->pct * 1120 / 100);
        e->flags = 0;
    }
}

// The same rule as the device (power_policy.c), on the computer's clock in ms. The window opens at the first
// request, as a reset does on the device.
static pw_awake_t s_aw;
static bool s_opened;
static int64_t now_ms(void) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; }
static void open_once(void) { if (!s_opened) { s_opened = true; pw_awake_open(&s_aw, now_ms()); } }

void power_activity(bool deliberate)
{
    if (!sleep_mode_now()) return;
    open_once();
    pw_awake_request(&s_aw, now_ms(), deliberate);
}

void power_keep_awake(int minutes)
{
    open_once();
    pw_awake_keep(&s_aw, now_ms(), minutes);
}

void power_busy(bool on) { (void)on; }

void power_state_json(cJSON *out)
{
    config_t *c = malloc(sizeof *c);
    if (!c) return;
    config_snapshot(c);
    fake_history();
    power_report_t r = { .sleep_mode = power_sleep_mode(c), .usb = false, .run = "awake", .wake = "reset",
                         .interval_minutes = c->battery_minutes, .level = PW_BAT_OK, .hist = s_hist, .nhist = s_nhist };
    if (s_nhist > 0) { r.mv = s_hist[s_nhist - 1].mv; r.pct = s_hist[s_nhist - 1].pct; }
    int64_t now = now_ms(), until = pw_awake_until(&s_aw), sleeps = pw_awake_sleeps_at(&s_aw);
    if (r.sleep_mode && until > now) r.awake_until = until / 1000;
    if (r.sleep_mode && sleeps > now) r.sleeps_at = sleeps / 1000;
    if (r.sleep_mode) r.next_refresh = time(NULL) + c->battery_minutes * 60;
    power_report_json(&r, out);
    free(c);
}
