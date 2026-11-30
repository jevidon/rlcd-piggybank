// Sleeping between refreshes on battery (0.5.0). Off unless Device -> "Sleep between refreshes on battery" is
// on and Device -> Running on is Battery; then, while no USB host is connected, the chip and Wi-Fi sleep and
// the panel keeps showing the last picture. power_policy.h holds the decisions; this file carries them out.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"
#include "config.h"
#include "power_policy.h"
#include "sync.h"

// True when the device should sleep between refreshes: the setting is on and it runs on battery.
bool power_sleep_mode(const config_t *c);

// First thing after the settings and the battery reading: why the chip is running, how long a button was
// held, whether a USB host is there, and what this wake does.
void power_early(const config_t *c, int mv, int pct);
pw_run_t power_run(void);
bool power_panel_held(void);                 // st7305_resume() instead of st7305_init()
const sync_snap_t *power_snapshot(void);     // the results from before the sleep, or NULL
bool power_quiet(void);                      // a refresh run in progress: no drawing until it is done
void power_drawn(void);                      // the display task drew (for the timing in the wake log)
// Face, low or empty runs: draw from the remembered numbers and sleep, without Wi-Fi. Does not return.
void power_offline_run(void);
// The power task: watches the window, the refresh and the USB port, and puts the device to sleep.
void power_start(void);

// Dashboard requests keep it awake: each one moves the end of the window to five minutes from now. A page's
// own polling (deliberate false) does so only up to 15 minutes after the last deliberate act: the wake that
// opened the dashboard, a change, a test, refresh now, keep awake; and not at all on a refresh wake until a
// deliberate act (0.5.2, pw_awake_request()).
void power_activity(bool deliberate);
void power_keep_awake(int minutes);          // "keep awake": 1 to 120 minutes, not limited
void power_busy(bool on);                    // a firmware update: never sleep in the middle of it

// Wi-Fi: the access point of the last refresh, for joining quickly; and the clock, set about once a day.
bool power_ap_hint(const char *ssid, uint8_t bssid[6], int *channel);
void power_note_ap(const char *ssid, const uint8_t bssid[6], int channel, int rssi);
bool power_sntp_skip(void);
void power_note_sntp(void);

// For /api/state (portable: power_json.c builds it from a report).
typedef struct {
    bool sleep_mode, usb;
    const char *run, *wake;
    int64_t awake_until;                     // epoch seconds; 0 = no window
    int64_t sleeps_at;                       // epoch seconds: when it sleeps if an open page keeps polling (0.5.2); 0 = not planned
    bool refresh_only;                       // a refresh wake nobody opened the dashboard on: it sleeps once the refresh is done
    int64_t next_refresh;                    // epoch seconds of the next timer wake, when planned; 0 = none
    int interval_minutes;
    int mv, pct;
    pw_battery_t level;
    const pw_sample_t *hist;
    int nhist;
} power_report_t;
void power_report_json(const power_report_t *r, cJSON *out);
void power_state_json(cJSON *out);

// Console: one sleep of the given length even with USB connected (the port drops and comes back), and the
// record of the last wakes. With refresh (0.5.1), the wake after it runs exactly as a timer refresh on battery,
// whatever the settings and USB, for that one wake; then it sleeps 5 s and wakes as after a plain test, so the
// record can be read. The record has each wake's wallets checked and Wi-Fi join time, and the log lines of the
// last refresh, face, low or empty wake.
void power_sleep_test(int seconds, bool refresh);
void power_print_log(void);

// The names used in the report and the logs.
const char *power_run_name(pw_run_t r);
const char *power_wake_name(pw_wake_t w);
