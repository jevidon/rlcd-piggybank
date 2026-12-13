// Sleeping between refreshes on battery (0.5.0; the dashboard limit 0.5.2): the decisions in main/power_policy.c, case by case.
// Power source x setting x wake cause x battery level x awake window -> what the wake does, whether to sleep
// and for how long; the time limit on a refresh; low and empty battery; the battery estimate.
#include "check.h"
#include "power_policy.h"
#include <string.h>
#include <math.h>

int host_verbose;

static const char *RUN[] = { "awake", "refresh", "face", "low", "empty" };

int main(void)
{
    /* ---------- battery level, with hysteresis ---------- */
    CHECK("battery: no reading counts as fine", pw_battery_level(0, PW_BAT_LOW) == PW_BAT_OK, "");
    CHECK("battery: 3.90 V fine", pw_battery_level(3900, PW_BAT_OK) == PW_BAT_OK, "");
    CHECK("battery: 3.44 V low", pw_battery_level(3440, PW_BAT_OK) == PW_BAT_LOW, "");
    CHECK("battery: 3.29 V empty", pw_battery_level(3290, PW_BAT_OK) == PW_BAT_EMPTY, "");
    CHECK("battery: low stays low until 3.55 V", pw_battery_level(3500, PW_BAT_LOW) == PW_BAT_LOW && pw_battery_level(3550, PW_BAT_LOW) == PW_BAT_OK, "");
    CHECK("battery: empty stays empty until 3.45 V, then low", pw_battery_level(3400, PW_BAT_EMPTY) == PW_BAT_EMPTY &&
          pw_battery_level(3450, PW_BAT_EMPTY) == PW_BAT_LOW && pw_battery_level(3560, PW_BAT_EMPTY) == PW_BAT_OK, "");
    CHECK("battery: a fine one dipping to 3.50 V is still fine", pw_battery_level(3500, PW_BAT_OK) == PW_BAT_OK, "");

    /* ---------- battery percent (0.5.3: a curve, not 3.0 to 4.12 V in a line) ---------- */
    CHECK("percent: 4.06 V and above full, on the charger too", pw_battery_pct(4060) == 100 && pw_battery_pct(4095) == 100, "%d", pw_battery_pct(4060));
    CHECK("percent: 3.30 V and below empty, no reading 0", pw_battery_pct(3300) == 0 && pw_battery_pct(3100) == 0 && pw_battery_pct(0) == 0, "");
    CHECK("percent: about 5% where it stops joining Wi-Fi (was 39%)", pw_battery_pct(PW_LOW_MV) == 5 && pw_battery_pct(3447) == 4,
          "%d %d", pw_battery_pct(PW_LOW_MV), pw_battery_pct(3447));
    CHECK("percent: 4.00 V 85%, 3.60 V 28%, 3.80 V half way", pw_battery_pct(4000) == 85 && pw_battery_pct(3600) == 28 && pw_battery_pct(3800) == 56,
          "%d %d %d", pw_battery_pct(4000), pw_battery_pct(3600), pw_battery_pct(3800));
    {
        bool mono = true;
        for (int mv = 3000; mv <= 4300; mv++) {
            int p = pw_battery_pct(mv), q = pw_battery_pct(mv - 1);
            mono &= p >= 0 && p <= 100 && p >= q;
        }
        CHECK("percent: never falls as the voltage rises, always 0 to 100", mono, "");
    }

    /* ---------- what a wake does: every wake x setting x USB x battery x KEY action ---------- */
    struct { pw_wake_t w; bool sm, usb; pw_battery_t b; const char *key; pw_run_t want; } P[] = {
        // the setting off, or a USB host there: always as before 0.5.0
        { PW_WAKE_RESET, false, false, PW_BAT_OK, "face", PW_RUN_AWAKE },
        { PW_WAKE_TIMER, false, false, PW_BAT_OK, "face", PW_RUN_AWAKE },
        { PW_WAKE_SHORT, false, false, PW_BAT_LOW, "face", PW_RUN_AWAKE },
        { PW_WAKE_TIMER, true, true, PW_BAT_OK, "face", PW_RUN_AWAKE },
        { PW_WAKE_TIMER, true, true, PW_BAT_EMPTY, "face", PW_RUN_AWAKE },
        { PW_WAKE_SHORT, true, true, PW_BAT_OK, "face", PW_RUN_AWAKE },
        // on battery with the setting on
        { PW_WAKE_RESET, true, false, PW_BAT_OK, "face", PW_RUN_AWAKE },
        { PW_WAKE_RESET, true, false, PW_BAT_EMPTY, "face", PW_RUN_AWAKE },     // a reset always opens the dashboard
        { PW_WAKE_TEST, true, false, PW_BAT_OK, "face", PW_RUN_AWAKE },
        { PW_WAKE_TIMER, true, false, PW_BAT_OK, "face", PW_RUN_REFRESH },
        { PW_WAKE_TIMER, true, false, PW_BAT_LOW, "face", PW_RUN_LOW },
        { PW_WAKE_TIMER, true, false, PW_BAT_EMPTY, "face", PW_RUN_EMPTY },
        { PW_WAKE_SHORT, true, false, PW_BAT_OK, "face", PW_RUN_FACE },
        { PW_WAKE_SHORT, true, false, PW_BAT_LOW, "face", PW_RUN_FACE },
        { PW_WAKE_SHORT, true, false, PW_BAT_OK, "privacy", PW_RUN_FACE },
        { PW_WAKE_SHORT, true, false, PW_BAT_OK, "refresh", PW_RUN_REFRESH },
        { PW_WAKE_SHORT, true, false, PW_BAT_LOW, "refresh", PW_RUN_LOW },
        { PW_WAKE_LONG, true, false, PW_BAT_OK, "face", PW_RUN_AWAKE },
        { PW_WAKE_LONG, true, false, PW_BAT_LOW, "face", PW_RUN_AWAKE },
        { PW_WAKE_LONG, true, false, PW_BAT_EMPTY, "face", PW_RUN_EMPTY },
    };
    for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) {
        pw_run_t got = pw_plan(P[i].w, P[i].sm, P[i].usb, P[i].b, P[i].key);
        char name[160];
        snprintf(name, sizeof name, "plan: wake %d, setting %s, USB %s, battery %d, KEY %s -> %s", P[i].w, P[i].sm ? "on" : "off",
                 P[i].usb ? "yes" : "no", P[i].b, P[i].key, RUN[P[i].want]);
        CHECK(name, got == P[i].want, "got %s", RUN[got]);
    }

    /* ---------- while awake: sleep now or not ---------- */
    pw_now_t n;
    memset(&n, 0, sizeof n);
    n.sleep_mode = false; n.run = PW_RUN_AWAKE; n.now_ms = 10 * 3600 * 1000LL;
    CHECK("awake: the setting off never sleeps", !pw_should_sleep(&n), "");
    n.sleep_mode = true; n.usb = true;
    CHECK("awake: a USB host keeps it awake", !pw_should_sleep(&n), "");
    n.usb = false; n.busy = true;
    CHECK("awake: never in the middle of a firmware update", !pw_should_sleep(&n), "");
    n.busy = false; n.window_ms = n.now_ms + 1000;
    CHECK("awake: the dashboard window keeps it awake", !pw_should_sleep(&n), "");
    n.window_ms = n.now_ms - 1;
    CHECK("awake: after the window, it sleeps", pw_should_sleep(&n), "");

    memset(&n, 0, sizeof n);
    n.sleep_mode = true; n.run = PW_RUN_REFRESH; n.now_ms = 20000;
    CHECK("refresh: still checking at 20 s: stays awake", !pw_should_sleep(&n), "");
    n.cycle_done = true;
    CHECK("refresh: done: sleeps at once", pw_should_sleep(&n), "");
    n.cycle_done = false; n.now_ms = PW_CAP_S * 1000LL;
    CHECK("refresh: not done at the time limit (90 s): sleeps anyway, keeping the last numbers", pw_should_sleep(&n), "");
    n.has_liquid = true;
    CHECK("refresh: with a Liquid wallet the limit is 180 s", !pw_should_sleep(&n), "");
    n.now_ms = PW_CAP_LIQUID_S * 1000LL;
    CHECK("  and at 180 s it sleeps", pw_should_sleep(&n), "");
    n.now_ms = 30000; n.window_ms = 40000; n.cycle_done = true;
    CHECK("refresh: someone opened the dashboard during it: stays awake for the window", !pw_should_sleep(&n), "");
    n.usb = true; n.window_ms = 0;
    CHECK("refresh: a USB host plugged in meanwhile: stays awake", !pw_should_sleep(&n), "");
    memset(&n, 0, sizeof n);
    n.sleep_mode = true; n.now_ms = 3000;
    n.run = PW_RUN_FACE;
    CHECK("face: sleeps once drawn", pw_should_sleep(&n), "");
    n.run = PW_RUN_LOW;
    CHECK("low: sleeps once drawn", pw_should_sleep(&n), "");
    n.run = PW_RUN_EMPTY;
    CHECK("empty: sleeps once drawn", pw_should_sleep(&n), "");

    /* ---------- how long to sleep ---------- */
    int64_t t0 = 1795000000;
    CHECK("sleep: a refresh that started 40 s ago sleeps the rest of the hour", pw_sleep_seconds(t0 + 40, t0, 3600, PW_BAT_OK) == 3560,
          "%u", pw_sleep_seconds(t0 + 40, t0, 3600, PW_BAT_OK));
    CHECK("sleep: overdue (after a long dashboard window): in 60 s", pw_sleep_seconds(t0 + 5000, t0, 3600, PW_BAT_OK) == 60, "%u",
          pw_sleep_seconds(t0 + 5000, t0, 3600, PW_BAT_OK));
    CHECK("sleep: no clock yet: a whole interval", pw_sleep_seconds(0, 0, 1800, PW_BAT_OK) == 1800, "");
    CHECK("sleep: never refreshed: a whole interval", pw_sleep_seconds(t0, 0, 900, PW_BAT_OK) == 900, "");
    CHECK("sleep: low battery: a whole interval (the wake only reads the battery)", pw_sleep_seconds(t0 + 10, t0, 3600, PW_BAT_LOW) == 3600, "");
    CHECK("sleep: low battery, last refresh long ago: still a whole interval, not 60 s (0.5.3)",
          pw_sleep_seconds(t0 + 5 * 3600, t0, 1800, PW_BAT_LOW) == 1800, "%u", pw_sleep_seconds(t0 + 5 * 3600, t0, 1800, PW_BAT_LOW));
    CHECK("sleep: empty: six hours, only to read the battery", pw_sleep_seconds(t0 + 10, t0, 3600, PW_BAT_EMPTY) == PW_EMPTY_CHECK_S, "");
    CHECK("sleep: never less than 60 s, never more than the interval", pw_sleep_seconds(t0 + 3590, t0, 3600, PW_BAT_OK) == 60 &&
          pw_sleep_seconds(t0 - 100, t0, 3600, PW_BAT_OK) == 3600, "");
    static const int IV[] = { 15, 30, 60, 120, 240, 720 };
    bool all = true;
    for (int i = 0; i < 6; i++) all &= pw_sleep_seconds(t0 + 30, t0, IV[i] * 60, PW_BAT_OK) == (uint32_t)(IV[i] * 60 - 30);
    CHECK("sleep: each battery interval (15 min to 12 h) is kept", all, "");

    /* ---------- a day on battery, wake by wake ---------- */
    {
        int64_t clock = t0, last = 0;
        int refreshes = 0, faces = 0, low_wakes = 0;
        bool low_sleeps_ok = true;
        pw_battery_t bat = PW_BAT_OK;
        int mv = 3700;
        bool ok = true;
        // reset, five minutes of dashboard, then hourly refreshes; a short press at 14:30; the battery falls
        pw_run_t r = pw_plan(PW_WAKE_RESET, true, false, bat, "face");
        ok &= r == PW_RUN_AWAKE;
        clock += PW_WINDOW_S;
        last = clock;
        uint32_t s = pw_sleep_seconds(clock, last, 3600, bat);
        ok &= s == 3600;
        for (int h = 0; h < 24; h++) {
            clock += s;
            mv -= 12;
            bat = pw_battery_level(mv, bat);
            r = pw_plan(PW_WAKE_TIMER, true, false, bat, "face");
            if (r == PW_RUN_REFRESH) { refreshes++; last = clock; clock += 25; }
            else clock += 1;
            if (h == 4) { faces += pw_plan(PW_WAKE_SHORT, true, false, bat, "face") == PW_RUN_FACE; }
            s = pw_sleep_seconds(clock, last, 3600, bat);
            if (r == PW_RUN_LOW) { low_wakes++; low_sleeps_ok &= s == 3600; }
        }
        CHECK("a day: 3.70 V falling 12 mV an hour: refreshes until it is low, then stops joining Wi-Fi", ok && refreshes > 0 &&
              refreshes < 24 && bat == PW_BAT_LOW && faces == 1, "refreshes %d bat %d mv %d", refreshes, bat, mv);
        CHECK("a day:   and once low it still wakes only hourly, not every minute (0.5.3)", low_wakes > 1 && low_sleeps_ok,
              "low wakes %d", low_wakes);
    }

    /* ---------- the battery estimate ---------- */
    pw_sample_t h[64];
    int nh = 0;
    for (int i = 0; i < 10; i++) h[nh++] = (pw_sample_t){ (uint32_t)(t0 + i * 3600), 3900, (uint8_t)(80 - i / 10), 0 };
    double per;
    CHECK("estimate: ten hours of history is not enough", pw_days_left(h, nh, &per) < 0, "");
    nh = 0;
    for (int i = 0; i < 49; i++) h[nh++] = (pw_sample_t){ (uint32_t)(t0 + i * 3600), (uint16_t)(3900 - i), (uint8_t)(90 - i * 10 / 48), 0 };
    double d = pw_days_left(h, nh, &per);
    CHECK("estimate: two days falling 5% a day from 90%: about 16 days left", d > 14 && d < 18 && fabs(per - 5) < 0.6, "days %.1f per %.2f", d, per);
    h[20].flags = PW_SAMPLE_USB;
    d = pw_days_left(h, nh, &per);
    CHECK("estimate: on USB at hour 20: only the 28 hours after count", d > 14 && d < 18, "days %.1f", d);
    h[20].flags = 0;
    h[30].mv += 300;                                     // a charge
    for (int i = 30; i < nh; i++) h[i].pct = (uint8_t)(h[i].pct + 5);
    d = pw_days_left(h, nh, &per);
    CHECK("estimate: a charge at hour 30 starts again (18 hours since: not enough)", d < 0, "days %.1f", d);
    nh = 0;
    for (int i = 0; i < 30; i++) h[nh++] = (pw_sample_t){ (uint32_t)(t0 + i * 3600), 4100, 98, 0 };
    CHECK("estimate: not falling: no estimate", pw_days_left(h, nh, &per) < 0, "");

    /* ---------- 0.5.2: a page left open keeps it awake at most 15 minutes after the last deliberate act ---------- */
    {
        const int64_t S = 1000, M = 60 * S, POLL = 3 * S;        // the page asks for the state and the picture every 3 s
        // the state of the dashboard after a wake that opened it, with a page polling until t (ms), checked by the minute
        pw_now_t w = { .sleep_mode = true, .run = PW_RUN_AWAKE };
        #define AWAKE_AT(a, t) (w.now_ms = (t), w.window_ms = pw_awake_until(&(a)), !pw_should_sleep(&w))
        pw_awake_t a = { 0 };
        pw_awake_open(&a, 0);
        int64_t slept = -1;
        for (int64_t t = 0; t <= 40 * M && slept < 0; t += POLL) {
            if (!AWAKE_AT(a, t)) { slept = t; break; }
            pw_awake_request(&a, t, false);
        }
        CHECK("limit: polls alone after a reset: asleep at 15 min, not before", slept == 15 * M, "asleep at %lld s", (long long)(slept / S));
        CHECK("limit:   and the record can say the limit ended it", pw_awake_limited(&a, 15 * M), "");
        CHECK("limit:   what the page said all along: asleep at 15 min", pw_awake_sleeps_at(&a) == 15 * M, "%lld", (long long)pw_awake_sleeps_at(&a));
        CHECK("limit:   polls after it do not wake it up again", (pw_awake_request(&a, 15 * M + POLL, false), pw_awake_until(&a) == 15 * M), "");

        // a deliberate act at minute 14 gives 15 more
        memset(&a, 0, sizeof a);
        pw_awake_open(&a, 0);
        slept = -1;
        for (int64_t t = 0; t <= 60 * M; t += POLL) {
            if (!AWAKE_AT(a, t)) { slept = t; break; }
            pw_awake_request(&a, t, t == 14 * M);                // at minute 14: a setting saved
        }
        CHECK("limit: a setting saved at minute 14: asleep at 29 min", slept == 29 * M, "asleep at %lld s", (long long)(slept / S));
        CHECK("limit:   the page says 29 min from minute 14 on", (memset(&a, 0, sizeof a), pw_awake_open(&a, 0), pw_awake_request(&a, 14 * M, true),
                                                                   pw_awake_sleeps_at(&a) == 29 * M), "%lld", (long long)pw_awake_sleeps_at(&a));

        // without polls: five minutes after the last request, as before 0.5.2
        memset(&a, 0, sizeof a);
        pw_awake_open(&a, 0);
        pw_awake_request(&a, 2 * M, true);
        CHECK("limit: page closed after a save at minute 2: awake at 6:59, asleep at 7:00", AWAKE_AT(a, 7 * M - S) && !AWAKE_AT(a, 7 * M), "");
        CHECK("limit:   a quiet end is not the limit", !pw_awake_limited(&a, 7 * M), "");
        memset(&a, 0, sizeof a);
        pw_awake_open(&a, 0);
        pw_awake_request(&a, 12 * M, false);
        CHECK("limit: a single poll at minute 12 still gets its 3 more minutes (to the limit)", AWAKE_AT(a, 15 * M - S) && !AWAKE_AT(a, 15 * M), "");

        // keep awake beats it
        memset(&a, 0, sizeof a);
        pw_awake_open(&a, 0);
        pw_awake_request(&a, 1 * M, true);                       // /api/awake is a deliberate act too
        pw_awake_keep(&a, 1 * M, 30);
        slept = -1;
        for (int64_t t = 0; t <= 60 * M; t += POLL) {
            if (!AWAKE_AT(a, t)) { slept = t; break; }
            pw_awake_request(&a, t, false);
        }
        CHECK("limit: keep awake 30 min at minute 1, page polling: awake until 31 min", slept == 31 * M, "asleep at %lld s", (long long)(slept / S));
        CHECK("limit:   the page says 31 min", pw_awake_sleeps_at(&a) == 31 * M, "%lld", (long long)pw_awake_sleeps_at(&a));
        memset(&a, 0, sizeof a);
        pw_awake_keep(&a, 0, 500);
        CHECK("limit: keep awake is held to two hours", pw_awake_until(&a) == 120 * M, "");

        // USB attached, or the setting off: no limit
        memset(&a, 0, sizeof a);
        pw_awake_open(&a, 0);
        w.usb = true;
        bool always = true;
        for (int64_t t = 0; t <= 60 * M; t += POLL) { always &= AWAKE_AT(a, t); pw_awake_request(&a, t, w.usb); }   // power.c: every request counts while USB is there
        CHECK("limit: a USB host attached: polled for an hour, still awake", always, "");
        w.usb = false;
        slept = -1;
        for (int64_t t = 60 * M; t <= 120 * M; t += POLL) {
            if (!AWAKE_AT(a, t)) { slept = t; break; }
            pw_awake_request(&a, t, false);
        }
        CHECK("limit:   unplugged at 60 min with the page still polling: asleep 15 min later", slept == 75 * M, "asleep at %lld s",
              (long long)(slept / S));
        memset(&a, 0, sizeof a);
        pw_awake_open(&a, 0);
        w.sleep_mode = false;
        always = true;
        for (int64_t t = 0; t <= 60 * M; t += POLL) { always &= AWAKE_AT(a, t); pw_awake_request(&a, t, false); }
        CHECK("limit: the setting off: no change, never sleeps", always, "");
        w.sleep_mode = true;

        // a refresh wake (timer, or a short press with KEY = refresh): polls are answered but keep nothing awake
        const int64_t step = S / 2;                              // the power task looks every 500 ms
        int64_t alone = -1, polled = -1;
        bool counted = false;
        for (int pass = 0; pass < 2; pass++) {
            memset(&a, 0, sizeof a);
            a.refresh_wake = true;                               // power_early() on a refresh run
            w.run = PW_RUN_REFRESH; w.cycle_done = false;
            int64_t slept = -1;
            for (int64_t t = 0; t <= 60 * M; t += step) {
                w.cycle_done = t >= 10 * S;                      // the refresh is done after 10 s
                if (!AWAKE_AT(a, t)) { slept = t; break; }
                if (pass == 1 && t >= 2 * S && t % POLL == 0) counted |= pw_awake_request(&a, t, false);   // a page polling from 2 s
            }
            if (pass == 0) alone = slept; else polled = slept;
        }
        CHECK("refresh wake: polled by a page, asleep when the refresh is done, as without the page", polled == alone && alone == 10 * S,
              "alone %lld ms, polled %lld ms", (long long)alone, (long long)polled);
        CHECK("refresh wake:   the polls did not count", !counted && a.window_ms == 0 && pw_awake_until(&a) == 0, "");
        CHECK("refresh wake:   recorded as the refresh's own result, not the dashboard limit", !pw_awake_limited(&a, polled), "");
        CHECK("refresh wake:   nothing for the page to say about the dashboard", pw_awake_sleeps_at(&a) == 0, "");
        // never done: the time limit, polled or not
        memset(&a, 0, sizeof a);
        a.refresh_wake = true;
        w.cycle_done = false; w.has_liquid = true;
        slept = -1;
        for (int64_t t = 0; t <= 60 * M; t += step) {
            if (!AWAKE_AT(a, t)) { slept = t; break; }
            if (t % POLL == 0) pw_awake_request(&a, t, false);
        }
        CHECK("refresh wake: a Liquid refresh that never finishes, polled: asleep at its 180 s limit", slept == PW_CAP_LIQUID_S * S, "asleep at %lld ms",
              (long long)slept);
        w.has_liquid = false;
        // a save during it opens the dashboard: from then the 15-minute rule
        memset(&a, 0, sizeof a);
        a.refresh_wake = true;
        bool save_counted = false, polls_before = false;
        slept = -1;
        for (int64_t t = 0; t <= 60 * M; t += step) {
            w.cycle_done = t >= 10 * S;
            if (!AWAKE_AT(a, t)) { slept = t; break; }
            if (t == 5 * S) save_counted = pw_awake_request(&a, t, true);           // a setting saved 5 s into the wake
            else if (t % POLL == 0) { bool c = pw_awake_request(&a, t, false); if (t < 5 * S) polls_before |= c; }
        }
        CHECK("refresh wake: a save 5 s in opens the dashboard; polls then keep it 15 min after the save", save_counted && !polls_before &&
              slept == 5 * S + 15 * M, "asleep at %lld s", (long long)(slept / S));
        CHECK("refresh wake:   and that end is the dashboard limit", pw_awake_limited(&a, slept), "");
        // wakes that open the dashboard on purpose are unchanged
        memset(&a, 0, sizeof a);
        w.run = PW_RUN_AWAKE;
        pw_awake_open(&a, 0);                                    // a long press (or a reset)
        slept = -1;
        for (int64_t t = 0; t <= 60 * M; t += POLL) {
            if (!AWAKE_AT(a, t)) { slept = t; break; }
            pw_awake_request(&a, t, false);
        }
        CHECK("long press or reset, polled: unchanged, asleep 15 min after the wake", slept == 15 * M, "asleep at %lld s", (long long)(slept / S));
        #undef AWAKE_AT
    }

    return SUMMARY("power");
}
