// When to sleep between refreshes on battery (0.5.0; the dashboard limit 0.5.2): the decisions only, with no hardware in them, so the
// host tests can run every case. power.c reads the hardware and carries the decisions out.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Why the chip is running.
typedef enum {
    PW_WAKE_RESET,         // power on, reset button, restart, flashing: anything but a wake from our own sleep
    PW_WAKE_TIMER,         // the refresh timer
    PW_WAKE_SHORT,         // KEY or BOOT pressed briefly
    PW_WAKE_LONG,          // KEY or BOOT held for 2 seconds
    PW_WAKE_TEST,          // the end of a console "sleep N" test
} pw_wake_t;

// What this wake does.
typedef enum {
    PW_RUN_AWAKE,          // as before 0.5.0: Wi-Fi, dashboard, sync on the usual interval (sleeps later if allowed)
    PW_RUN_REFRESH,        // timer wake on battery: join Wi-Fi, check every wallet and the price, redraw, sleep
    PW_RUN_FACE,           // short press on battery: show the next face from remembered numbers, sleep; no Wi-Fi
    PW_RUN_LOW,            // battery low: redraw with the low-battery mark, sleep; no Wi-Fi
    PW_RUN_EMPTY,          // battery nearly empty: redraw with the empty mark, sleep long; no Wi-Fi
} pw_run_t;

// Battery thresholds, in millivolts, measured at wake before the radio starts.
#define PW_LOW_MV        3450     // below: no Wi-Fi on timer wakes, low-battery mark
#define PW_LOW_CLEAR_MV  3550     // back to normal from low at or above this
#define PW_EMPTY_MV      3300     // below: no timer refreshes at all
#define PW_EMPTY_CLEAR_MV 3450    // back to low from empty at or above this
#define PW_EMPTY_CHECK_S (6 * 3600)   // when empty, wake this often only to read the battery (charging is not a wake source)

#define PW_WINDOW_S      300      // awake after a reset or a long press, and after dashboard activity
#define PW_POLL_LIMIT_S  900      // an open page's own polling keeps it awake at most this long after the last deliberate act (0.5.2)
#define PW_CAP_S         90       // longest a timer refresh may stay awake
#define PW_CAP_LIQUID_S  180      // the same when a Liquid wallet is in the list (a node scan takes a while)
#define PW_MIN_SLEEP_S   60       // never sleep for less than this

typedef enum { PW_BAT_OK, PW_BAT_LOW, PW_BAT_EMPTY } pw_battery_t;

// The charge left, in percent, from a reading at rest (0.5.3). Not a straight line from 3.0 V to 4.12 V as before,
// which said 39% where the cell had about 5% left: a lithium cell holds most of its charge between about 4.0 and
// 3.6 V and then falls quickly. The points are this board's own readings over a discharge at a steady 30-minute
// refresh (December 2026): 4.06 V just off the charger is full, 3.45 V (PW_LOW_MV) leaves about 5%, and 3.30 V
// (PW_EMPTY_MV) is taken as empty. Between 4.00 and 3.60 V there were no readings kept, so that stretch is a line.
int pw_battery_pct(int mv);

// The battery level from a reading, with hysteresis from the level before (PW_BAT_OK when the reading is 0, unknown).
pw_battery_t pw_battery_level(int mv, pw_battery_t before);

// What a wake does. sleep_mode: the setting is on and the device runs on battery. usb: a USB host is connected
// (the only external power the board can tell apart). key_action: the KEY button's setting ("face", "privacy",
// "refresh").
pw_run_t pw_plan(pw_wake_t wake, bool sleep_mode, bool usb, pw_battery_t bat, const char *key_action);

// Who keeps the device awake through the dashboard (0.5.2). All times are ms since boot.
// Every request that reaches the dashboard keeps it awake for PW_WINDOW_S after it. A deliberate act (the wake
// that opens the dashboard, a change, a test, "refresh now", "keep awake") also restarts PW_POLL_LIMIT_S; a
// page's own polling (state, picture, settings read back) extends the window only up to PW_POLL_LIMIT_S after
// the last deliberate act, so a forgotten page cannot keep the device awake for ever. "Keep awake" (up to two
// hours) is the owner's choice and is kept in full. On a wake that runs as a refresh (refresh_wake), polling
// does not keep it awake at all: the wake ends when the refresh is done or at its time limit, as if no page
// were open, until a deliberate act opens the dashboard; from then the rule above applies. Nothing here
// applies with a USB host or with the setting off: pw_should_sleep() never sleeps then.
typedef struct {
    int64_t window_ms;     // the request window ends here; 0 = none
    int64_t act_ms;        // the last deliberate act (0 = the wake itself)
    int64_t keep_ms;       // an explicit keep-awake ends here; 0 = none
    int64_t capped_ms;     // the last poll whose window the limit cut short; 0 = none since the last deliberate act
    bool refresh_wake;     // a refresh wake no deliberate act has opened yet: polls do not count
} pw_awake_t;
void pw_awake_open(pw_awake_t *a, int64_t now);                       // a wake that opens the dashboard (reset, long press)
// A request reached the dashboard. Returns false when it does not keep the device awake (a poll on a refresh wake).
bool pw_awake_request(pw_awake_t *a, int64_t now, bool deliberate);
void pw_awake_keep(pw_awake_t *a, int64_t now, int minutes);          // "keep awake" for 1 to 120 minutes
int64_t pw_awake_until(const pw_awake_t *a);                          // the dashboard keeps it awake until this; 0 = not at all
// When it sleeps if a page keeps polling and nothing else happens (what an open page should say).
int64_t pw_awake_sleeps_at(const pw_awake_t *a);
// The window is over only because of the limit: without it, the polling would still keep the device awake.
bool pw_awake_limited(const pw_awake_t *a, int64_t now);

// While awake: whether to go to sleep now.
typedef struct {
    bool sleep_mode;       // the setting is on and the device runs on battery
    bool usb;              // a USB host is connected
    pw_run_t run;          // what this wake is doing
    int64_t now_ms;        // since this boot
    int64_t window_ms;     // the dashboard keeps it awake until this (ms since boot, pw_awake_until()); 0 = none
    bool cycle_done;       // the refresh has checked every wallet and the price (worked or not)
    bool has_liquid;       // a Liquid wallet is in the list
    bool busy;             // something must not be cut short (a firmware update, a settings save)
} pw_now_t;
bool pw_should_sleep(const pw_now_t *n);

// How long to sleep. now and last_refresh are seconds on the clock (epoch); last_refresh 0 = never.
// interval_s: the battery refresh interval. Returns 0 for "no timer wake".
uint32_t pw_sleep_seconds(int64_t now, int64_t last_refresh, int interval_s, pw_battery_t bat);

// A battery reading kept in the history.
typedef struct { uint32_t t; uint16_t mv; uint8_t pct; uint8_t flags; } pw_sample_t;
#define PW_SAMPLE_USB 1           // taken with a USB host connected (charging, not counted for the estimate)

// Days of battery left from the history (oldest first), or -1 when there is not enough of it yet: at least
// PW_EST_MIN_H hours of samples on battery since the last charge, and a falling level.
#define PW_EST_MIN_H 24
double pw_days_left(const pw_sample_t *h, int n, double *pct_per_day);
