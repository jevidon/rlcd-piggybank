// When to sleep between refreshes on battery: see power_policy.h.
#include "power_policy.h"
#include <string.h>

int pw_battery_pct(int mv)
{
    static const struct { int mv, pct; } T[] = {     // highest first; see power_policy.h for where they come from
        { 4060, 100 }, { 4000, 85 }, { 3600, 28 }, { 3560, 20 }, { 3525, 13 }, { 3490, 9 }, { PW_LOW_MV, 5 }, { PW_EMPTY_MV, 0 },
    };
    const int n = sizeof T / sizeof T[0];
    if (mv >= T[0].mv) return 100;
    for (int i = 1; i < n; i++)
        if (mv >= T[i].mv) return T[i].pct + (mv - T[i].mv) * (T[i - 1].pct - T[i].pct) / (T[i - 1].mv - T[i].mv);
    return 0;
}

pw_battery_t pw_battery_level(int mv, pw_battery_t before)
{
    if (mv <= 0) return PW_BAT_OK;                       // no reading: do not hold back on a guess
    if (mv < PW_EMPTY_MV) return PW_BAT_EMPTY;
    if (before == PW_BAT_EMPTY && mv < PW_EMPTY_CLEAR_MV) return PW_BAT_EMPTY;
    if (mv < PW_LOW_MV) return PW_BAT_LOW;
    if (before != PW_BAT_OK && mv < PW_LOW_CLEAR_MV) return PW_BAT_LOW;
    return PW_BAT_OK;
}

pw_run_t pw_plan(pw_wake_t wake, bool sleep_mode, bool usb, pw_battery_t bat, const char *key_action)
{
    // Without the setting, or with a USB host there to power it, everything is as before 0.5.0.
    if (!sleep_mode || usb) return PW_RUN_AWAKE;
    switch (wake) {
    case PW_WAKE_TIMER:
        return bat == PW_BAT_EMPTY ? PW_RUN_EMPTY : bat == PW_BAT_LOW ? PW_RUN_LOW : PW_RUN_REFRESH;
    case PW_WAKE_SHORT:
        if (key_action && !strcmp(key_action, "refresh"))
            return bat == PW_BAT_EMPTY ? PW_RUN_EMPTY : bat == PW_BAT_LOW ? PW_RUN_LOW : PW_RUN_REFRESH;
        return PW_RUN_FACE;                               // the next face, or privacy on or off: no Wi-Fi needed
    case PW_WAKE_LONG:
        return bat == PW_BAT_EMPTY ? PW_RUN_EMPTY : PW_RUN_AWAKE;   // the dashboard, unless the battery cannot take it
    case PW_WAKE_RESET:
    case PW_WAKE_TEST:
    default:
        return PW_RUN_AWAKE;                              // a reset always gives the owner the dashboard for a while
    }
}

void pw_awake_open(pw_awake_t *a, int64_t now)
{
    a->act_ms = now;
    a->capped_ms = 0;
    if (now + PW_WINDOW_S * 1000LL > a->window_ms) a->window_ms = now + PW_WINDOW_S * 1000LL;
}

bool pw_awake_request(pw_awake_t *a, int64_t now, bool deliberate)
{
    if (!deliberate && a->refresh_wake) return false;    // a refresh wake: polls are answered, nothing more
    int64_t until = now + PW_WINDOW_S * 1000LL;
    if (deliberate) {
        a->act_ms = now;
        a->capped_ms = 0;
        a->refresh_wake = false;                          // opened on purpose: the dashboard rule from here on
    } else if (until > a->act_ms + PW_POLL_LIMIT_S * 1000LL) {
        until = a->act_ms + PW_POLL_LIMIT_S * 1000LL;      // polling alone: no further than the limit
        a->capped_ms = now;
    }
    if (until > a->window_ms) a->window_ms = until;
    return true;
}

void pw_awake_keep(pw_awake_t *a, int64_t now, int minutes)
{
    if (minutes < 1) minutes = 1;
    if (minutes > 120) minutes = 120;
    int64_t until = now + minutes * 60000LL;
    if (until > a->keep_ms) a->keep_ms = until;
}

int64_t pw_awake_until(const pw_awake_t *a) { return a->keep_ms > a->window_ms ? a->keep_ms : a->window_ms; }

int64_t pw_awake_sleeps_at(const pw_awake_t *a)
{
    if (a->refresh_wake) return pw_awake_until(a);     // whenever the refresh is done: not the dashboard's to say
    int64_t u = pw_awake_until(a), lim = a->act_ms + PW_POLL_LIMIT_S * 1000LL;
    return lim > u ? lim : u;
}

bool pw_awake_limited(const pw_awake_t *a, int64_t now)
{
    return a->capped_ms && now >= pw_awake_until(a) && now < a->capped_ms + PW_WINDOW_S * 1000LL;
}

bool pw_should_sleep(const pw_now_t *n)
{
    if (!n->sleep_mode || n->usb || n->busy) return false;
    if (n->window_ms && n->now_ms < n->window_ms) return false;       // the dashboard is open
    switch (n->run) {
    case PW_RUN_REFRESH: {
        int64_t cap = (n->has_liquid ? PW_CAP_LIQUID_S : PW_CAP_S) * 1000LL;
        return n->cycle_done || n->now_ms >= cap;
    }
    case PW_RUN_AWAKE:
        return true;                                      // the window is over
    default:
        return true;                                      // face, low, empty: drawn already
    }
}

uint32_t pw_sleep_seconds(int64_t now, int64_t last_refresh, int interval_s, pw_battery_t bat)
{
    if (bat == PW_BAT_EMPTY) return PW_EMPTY_CHECK_S;
    if (interval_s < PW_MIN_SLEEP_S) interval_s = PW_MIN_SLEEP_S;
    // A low wake only reads the battery and redraws. It never refreshes, so the last refresh only gets older and
    // every wake after the first would count as overdue: before 0.5.3 that meant a wake every 60 s while low.
    if (bat == PW_BAT_LOW) return (uint32_t)interval_s;
    if (now <= 0 || last_refresh <= 0 || last_refresh > now) return (uint32_t)interval_s;
    int64_t d = last_refresh + interval_s - now;
    if (d < PW_MIN_SLEEP_S) d = PW_MIN_SLEEP_S;          // overdue: refresh soon, but not straight away
    if (d > interval_s) d = interval_s;
    return (uint32_t)d;
}

double pw_days_left(const pw_sample_t *h, int n, double *pct_per_day)
{
    if (pct_per_day) *pct_per_day = 0;
    // only the samples since the last charge: after the last one taken on USB, or the last jump up in voltage
    int start = 0;
    for (int i = 1; i < n; i++)
        if ((h[i].flags & PW_SAMPLE_USB) || h[i].mv > h[i - 1].mv + 100 || h[i].t < h[i - 1].t) start = i;
    if (start < n && (h[start].flags & PW_SAMPLE_USB)) start++;
    int m = n - start;
    if (m < 4) return -1;
    const pw_sample_t *s = h + start;
    double span_h = (s[m - 1].t - s[0].t) / 3600.0;
    if (span_h < PW_EST_MIN_H) return -1;
    // least squares: percent against days
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int i = 0; i < m; i++) {
        double x = (s[i].t - s[0].t) / 86400.0, y = s[i].pct;
        sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    double den = m * sxx - sx * sx;
    if (den <= 0) return -1;
    double slope = (m * sxy - sx * sy) / den;            // percent per day, negative while it drains
    if (pct_per_day) *pct_per_day = -slope;
    if (slope > -0.1) return -1;                          // not falling (or too slowly to say)
    double now_pct = (sy - slope * sx) / m + slope * ((s[m - 1].t - s[0].t) / 86400.0);
    if (now_pct < 0) now_pct = 0;
    return now_pct / -slope;
}
