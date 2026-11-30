// Sleeping between refreshes on battery (0.5.0): the device side. See power.h and power_policy.h.
//
// Hardware (Waveshare ESP32-S3-RLCD-4.2 schematic):
// - KEY is GPIO18 and BOOT is GPIO0, each pulled up to VCC3V3 by 10 kOhm and pulled to ground by its button:
//   both RTC pins, so either wakes the chip (ext1, any low). VCC3V3 (TPS63020) stays on through deep sleep.
// - Nothing tells the chip that USB power is there: VBUS reaches the charger and the power path only, and the
//   charger's STAT pin is not wired to a GPIO. A USB host is seen by its SOF packets
//   (usb_serial_jtag_is_connected()); a plain charger or power bank cannot be told from the battery.
// - The panel runs from VCC3V3 too, so its memory and drive survive the chip's sleep (see st7305.c).
// - The SHTC3 humidity sensor idles at 45 uA after power-up until told to sleep (0.3 uA): done once per power-on.
#include "power.h"
#include "app.h"
#include "board.h"
#include "faces.h"
#include "net.h"
#include "st7305.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <sys/time.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/i2c_master.h"
#include "driver/usb_serial_jtag.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"

#define RTC_MAGIC 0x50425336u              // "PBS6" (0.5.1: the wake record and the log lines changed)
#define PW_HIST 168                        // battery readings kept: a week at one a hour
#define PW_LOG 8
#define PW_LINES 2048                      // the log lines of the last refresh, face, low or empty wake
#define HIST_SAVE_EVERY 12                 // to flash every 12 readings (twice a day at one an hour)
#define PIN_I2C_SDA 13
#define PIN_I2C_SCL 14

// How a wake ended (the record's result).
enum {
    RES_DONE,              // a refresh: every wallet that can be checked has a result from this wake, and the price was asked for
    RES_CUT,               // a refresh: the time limit came first; some wallets were checked, not all
    RES_OFFLINE,           // face, low or empty: drawn from the remembered numbers, without Wi-Fi (as planned)
    RES_TEST,              // the console's "sleep N"
    RES_NOTHING_NO_WIFI,   // a refresh: nothing checked, Wi-Fi did not connect in time
    RES_NOTHING,           // a refresh: nothing checked, Wi-Fi connected but the time limit came first
    RES_NO_WALLET,         // a refresh with no wallet that can be checked
    RES_WINDOW,            // an awake wake: the dashboard's window ended
    RES_DASH_LIMIT,        // a page was still polling, but nothing deliberate for PW_POLL_LIMIT_S (0.5.2)
};
static const char *RES_NAMES[] = { "done", "cut by the time limit", "drawn without Wi-Fi", "test",
                                   "nothing checked: no Wi-Fi", "nothing checked: time limit", "no wallet to check", "window ended",
                                   "dashboard limit" };

typedef struct {
    uint32_t t;
    uint8_t wake, run, result, test;       // test: the number of the console test this wake belongs to (0 = none)
    uint16_t mv;
    uint8_t ok, failed, unchecked, forced; // wallets with a result this wake: worked, did not; with none. forced: "sleep N refresh"
    uint32_t slept_s, planned_s;           // the sleep before this wake
    uint32_t awake_ms, first_draw_ms;      // this wake: awake for, first picture after (0 = none drawn)
    uint32_t wifi_ms;                      // this wake: Wi-Fi joined after (0 = not joined)
} pw_log_t;

// Kept in RTC memory: through deep sleep, lost at power-off or any other reset.
typedef struct {
    uint32_t magic;
    uint8_t panel_held, test, battery, shtc3_off;
    int64_t slept_at_us;                   // epoch microseconds when it went to sleep
    uint32_t planned_s;
    int64_t last_refresh, last_sntp;       // epoch seconds
    uint8_t ap_valid, ap_channel, ap_bssid[6], connected;
    int8_t rssi;
    char ap_ssid[33];
    uint8_t snap_valid;
    sync_snap_t snap;
    uint16_t hist_n, hist_head, hist_unsaved;
    pw_sample_t hist[PW_HIST];
    uint8_t log_n, log_head;
    pw_log_t log[PW_LOG];
    uint8_t test_seq;                      // console sleep tests so far
    uint8_t lines_run, lines_wake, lines_forced;
    uint16_t lines_len, lines_dropped;
    char lines[PW_LINES];                  // "<ms since boot> <message>\n" ...
} rtc_t;
static RTC_DATA_ATTR rtc_t R;

static pw_wake_t s_wake = PW_WAKE_RESET;
static pw_run_t s_run = PW_RUN_AWAKE;
static bool s_ours, s_usb, s_busy, s_quiet, s_sample_done;
static bool s_forced;                       // "sleep N refresh": this wake is a timer refresh on battery, whatever the settings and USB
static bool s_capture;                      // this wake's log lines go to R.lines
static uint8_t s_woke_test;                 // this wake ends console test #n ("sleep N" or "sleep N refresh"); 0 = not a test
static int s_mv, s_pct;
static pw_awake_t s_aw;                     // the dashboard's hold on the device (power_policy.h); under s_aw_mux
static portMUX_TYPE s_aw_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_first_draw_ms;
static int64_t s_wifi_ms;
static uint32_t s_slept_s;
static char s_notice[80];

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
// s_aw is changed by the web server and button tasks and read by the power task: a copy under the lock
static pw_awake_t aw_get(void) { taskENTER_CRITICAL(&s_aw_mux); pw_awake_t a = s_aw; taskEXIT_CRITICAL(&s_aw_mux); return a; }
static int64_t epoch_us(void) { struct timeval tv; gettimeofday(&tv, NULL); return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec; }

/* ---------- battery history ---------- */
static int hist_linear(pw_sample_t *out)
{
    int n = R.hist_n, start = (R.hist_head + PW_HIST - n) % PW_HIST;
    for (int i = 0; i < n; i++) out[i] = R.hist[(start + i) % PW_HIST];
    return n;
}

static void hist_save(void)
{
    pw_sample_t *lin = heap_caps_malloc(sizeof(pw_sample_t) * PW_HIST, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!lin) return;
    int n = hist_linear(lin);
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, "pwhist", lin, n * sizeof *lin) == ESP_OK && nvs_commit(h) == ESP_OK) R.hist_unsaved = 0;
        nvs_close(h);
    }
    free(lin);
}

static void hist_load(void)
{
    R.hist_n = R.hist_head = R.hist_unsaved = 0;
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof R.hist;
    if (nvs_get_blob(h, "pwhist", R.hist, &len) == ESP_OK) {
        R.hist_n = len / sizeof(pw_sample_t);
        R.hist_head = R.hist_n % PW_HIST;
    }
    nvs_close(h);
}

static void hist_add(void)
{
    if (s_sample_done || s_mv <= 0 || !time_is_valid()) return;
    s_sample_done = true;
    pw_sample_t *e = &R.hist[R.hist_head];
    e->t = (uint32_t)time(NULL);
    e->mv = (uint16_t)s_mv;
    e->pct = (uint8_t)s_pct;
    e->flags = s_usb ? PW_SAMPLE_USB : 0;
    R.hist_head = (R.hist_head + 1) % PW_HIST;
    if (R.hist_n < PW_HIST) R.hist_n++;
    if (++R.hist_unsaved >= HIST_SAVE_EVERY) hist_save();
}

static void log_add(uint8_t result, uint8_t test)
{
    sync_cycle_t y;
    sync_cycle_info(&y);
    pw_log_t *e = &R.log[R.log_head];
    memset(e, 0, sizeof *e);
    e->t = time_is_valid() ? (uint32_t)time(NULL) : 0;
    e->wake = (uint8_t)s_wake;
    e->run = (uint8_t)s_run;
    e->result = result;
    e->test = test;
    e->forced = s_forced;
    e->mv = (uint16_t)s_mv;
    e->ok = (uint8_t)y.ok;
    e->failed = (uint8_t)y.failed;
    e->unchecked = (uint8_t)y.unchecked;
    e->slept_s = s_slept_s;
    e->planned_s = R.planned_s;
    e->awake_ms = (uint32_t)now_ms();
    e->first_draw_ms = (uint32_t)s_first_draw_ms;
    e->wifi_ms = (uint32_t)s_wifi_ms;
    R.log_head = (R.log_head + 1) % PW_LOG;
    if (R.log_n < PW_LOG) R.log_n++;
}

// How this wake ended, from what the sync task has checked (see sync_cycle_t).
static uint8_t wake_result(void)
{
    pw_awake_t a = aw_get();
    if (pw_awake_limited(&a, now_ms())) return RES_DASH_LIMIT;
    if (s_run == PW_RUN_AWAKE) return RES_WINDOW;
    if (s_run != PW_RUN_REFRESH) return RES_OFFLINE;
    sync_cycle_t y;
    sync_cycle_info(&y);
    if (y.done) return y.usable ? RES_DONE : RES_NO_WALLET;
    if (y.ok + y.failed == 0) return y.connected || s_wifi_ms ? RES_NOTHING : RES_NOTHING_NO_WIFI;
    return RES_CUT;
}

// Every pb_log() line of a refresh, face, low or empty wake, kept through the sleep for "sleeplog". Called
// under the log's lock (util.c), so one line at a time. The oldest whole lines go when it is full.
static void line_tap(const char *msg)
{
    if (!s_capture) return;
    char line[128];
    int n = snprintf(line, sizeof line, "%6u %s", (unsigned)now_ms(), msg);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = sizeof line - 2;
    line[n++] = '\n';
    while (R.lines_len + n > PW_LINES) {
        const char *nl = memchr(R.lines, '\n', R.lines_len);
        int drop = nl ? (int)(nl - R.lines) + 1 : R.lines_len;
        memmove(R.lines, R.lines + drop, R.lines_len - drop);
        R.lines_len -= drop;
        R.lines_dropped++;
    }
    memcpy(R.lines + R.lines_len, line, n);
    R.lines_len += n;
}

/* ---------- boards parts we do not use ---------- */
static void shtc3_sleep(void)
{
    if (R.shtc3_off) return;
    i2c_master_bus_config_t bc = { .i2c_port = -1, .sda_io_num = PIN_I2C_SDA, .scl_io_num = PIN_I2C_SCL, .clk_source = I2C_CLK_SRC_DEFAULT,
                                   .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) return;
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x70, .scl_speed_hz = 100000 };
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(bus, &dc, &dev) == ESP_OK) {
        const uint8_t cmd[2] = { 0xB0, 0x98 };            // SHTC3 sleep (datasheet table 9)
        esp_err_t e = i2c_master_transmit(dev, cmd, 2, 50);
        pb_log("power: humidity sensor %s", e == ESP_OK ? "put to sleep" : "did not answer");
        R.shtc3_off = 1;
        i2c_master_bus_rm_device(dev);
    }
    i2c_del_master_bus(bus);
    gpio_reset_pin(PIN_I2C_SDA);
    gpio_reset_pin(PIN_I2C_SCL);
}

/* ---------- at boot ---------- */
static bool button_down(void) { return !gpio_get_level(PIN_KEY) || !gpio_get_level(PIN_BOOT); }

void power_early(const config_t *c, int mv, int pct)
{
    s_mv = mv;
    s_pct = pct;
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    s_ours = R.magic == RTC_MAGIC && (cause == ESP_SLEEP_WAKEUP_TIMER || cause == ESP_SLEEP_WAKEUP_EXT1);
    bool sm = power_sleep_mode(c);
    if (!s_ours) {
        memset(&R, 0, sizeof R);                          // RTC memory starts fresh after any other reset
        R.magic = RTC_MAGIC;
        if (!sm) { s_run = PW_RUN_AWAKE; return; }        // the setting is off: everything as before 0.5.0
        hist_load();
    }
    // the buttons as plain inputs again (ext1 left them as RTC pins)
    rtc_gpio_deinit(PIN_KEY);
    rtc_gpio_deinit(PIN_BOOT);
    gpio_config_t in = { .mode = GPIO_MODE_INPUT, .pin_bit_mask = (1ULL << PIN_KEY) | (1ULL << PIN_BOOT), .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&in);

    if (s_ours && R.slept_at_us && time_is_valid()) {
        int64_t d = (epoch_us() - R.slept_at_us) / 1000000;
        s_slept_s = d < 0 ? 0 : (uint32_t)d;
    }
    if (s_ours && cause == ESP_SLEEP_WAKEUP_TIMER && R.test) s_woke_test = R.test_seq;
    if (!s_ours) s_wake = PW_WAKE_RESET;
    else if (cause == ESP_SLEEP_WAKEUP_TIMER && R.test == 2) { s_wake = PW_WAKE_TIMER; s_forced = true; }   // "sleep N refresh"
    else if (cause == ESP_SLEEP_WAKEUP_TIMER) s_wake = R.test ? PW_WAKE_TEST : PW_WAKE_TIMER;
    else {
        // a button: held for two seconds is a long press (time since boot is about time since the press)
        while (button_down() && now_ms() < 2000) vTaskDelay(pdMS_TO_TICKS(20));
        s_wake = button_down() ? PW_WAKE_LONG : PW_WAKE_SHORT;
    }
    R.test = 0;

    // a USB host shows itself by its SOF packets within a few milliseconds
    vTaskDelay(pdMS_TO_TICKS(30));
    s_usb = usb_serial_jtag_is_connected();

    pw_battery_t bat = pw_battery_level(mv, (pw_battery_t)R.battery);
    R.battery = (uint8_t)bat;
    // a forced refresh runs as on battery with the setting on, for this one wake
    s_run = pw_plan(s_wake, sm || s_forced, s_usb && !s_forced, bat, c->key_action);
    if (s_run != PW_RUN_AWAKE) {
        // this wake's log lines are kept through the sleep, in place of the last such wake's
        R.lines_len = R.lines_dropped = 0;
        R.lines_run = (uint8_t)s_run;
        R.lines_wake = (uint8_t)s_wake;
        R.lines_forced = s_forced;
        s_capture = true;
        pb_log_set_tap(line_tap);
    }
    if (s_run == PW_RUN_REFRESH) {
        s_quiet = true;
        s_aw.refresh_wake = true;                         // an open page's polling does not keep a refresh awake (0.5.2)
        if (time_is_valid()) R.last_refresh = time(NULL);
    }
    if (sm && (s_wake == PW_WAKE_RESET || s_wake == PW_WAKE_LONG || s_wake == PW_WAKE_TEST)) pw_awake_open(&s_aw, now_ms());   // before any task
    if (s_ours)
        pb_log("power: woke (%s%s) after %u s asleep (planned %u), battery %d mV; this wake: %s", power_wake_name(s_wake),
               s_forced ? ", forced refresh from the console" : "", (unsigned)s_slept_s, (unsigned)R.planned_s, mv, power_run_name(s_run));
    else if (sm) pb_log("power: started; sleeping between refreshes is on (%s)", s_usb ? "USB host connected: staying awake" : "on battery");
    if (sm) shtc3_sleep();
}

pw_run_t power_run(void) { return s_run; }
bool power_panel_held(void) { return s_ours && R.panel_held; }
const sync_snap_t *power_snapshot(void) { return s_ours && R.snap_valid ? &R.snap : NULL; }
bool power_quiet(void) { return s_quiet; }

/* ---------- going to sleep ---------- */
static void set_notice(const config_t *c, bool sm)
{
    char n[80] = "";
    pw_awake_t a = aw_get();
    int64_t until = pw_awake_until(&a);
    bool window = until && now_ms() < until;
    pw_battery_t bat = (pw_battery_t)R.battery;
    if (sm && !s_usb && window) {
        if (time_is_valid()) {
            char t[16];
            fmt_clock(time(NULL) + (until - now_ms()) / 1000, !strcmp(c->clock, "12"), t, sizeof t);
            snprintf(n, sizeof n, "DASHBOARD OPEN UNTIL %s  %s.LOCAL", t, c->hostname);
        } else snprintf(n, sizeof n, "DASHBOARD OPEN FOR A FEW MINUTES  %s.LOCAL", c->hostname);
        str_upper(n);
    } else if (sm && !s_usb && bat == PW_BAT_EMPTY) strcpy(n, "BATTERY EMPTY: CHARGE IT, THEN PRESS KEY");
    else if (sm && !s_usb && bat == PW_BAT_LOW) strcpy(n, "BATTERY LOW: NOT UPDATING");
    if (strcmp(n, s_notice) != 0) {
        strcpy(s_notice, n);
        faces_notice(n);
        if (!s_quiet) ui_request();
    }
}

void power_drawn(void) { if (!s_first_draw_ms) s_first_draw_ms = now_ms(); }

static void wait_release(void)
{
    for (int i = 0; i < 150 && button_down(); i++) vTaskDelay(pdMS_TO_TICKS(20));   // up to 3 s
}

// Draws the last picture, keeps what is needed, and sleeps. Does not return.
static void go_to_sleep(const config_t *c, uint32_t seconds, uint8_t result, bool draw)
{
    s_quiet = true;                                       // the display task draws nothing more
    app_state_t *s = heap_caps_malloc(sizeof *s, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s) {
        sync_get(s);
        sync_settle(s);                                   // nothing still "checking" on a sleeping panel
        // the bottom bar: low or empty battery stays; the dashboard notice goes
        taskENTER_CRITICAL(&s_aw_mux);
        memset(&s_aw, 0, sizeof s_aw);
        taskEXIT_CRITICAL(&s_aw_mux);
        s_notice[0] = 1;                                  // force set_notice to apply
        set_notice(c, power_sleep_mode(c) || R.test);
        if (draw) {
            net_info_t n;
            net_get_info(&n);
            if (s_run == PW_RUN_FACE || s_run == PW_RUN_LOW || s_run == PW_RUN_EMPTY) {
                n.connected = R.connected;                // drawn without Wi-Fi: the signal as last seen
                n.rssi = R.rssi;
            } else {
                R.connected = n.connected;                // what the next offline wake shows
                if (n.connected) R.rssi = (int8_t)n.rssi;
            }
            ui_render_state(c, s, &n);
        }
        sync_snapshot_of(s, &R.snap);
        R.snap_valid = 1;
        free(s);
    }
    sync_cycle_t y;
    sync_cycle_info(&y);
    char wifi[24] = "not joined";
    if (s_wifi_ms) snprintf(wifi, sizeof wifi, "joined at %lld ms", (long long)s_wifi_ms);
    pb_log("power: this wake: %s; wallets %d ok, %d failed, %d not checked; Wi-Fi %s; first picture at %lld ms", RES_NAMES[result], y.ok,
           y.failed, y.unchecked, wifi, (long long)s_first_draw_ms);
    log_add(result, result == RES_TEST || s_forced ? R.test_seq : 0);
    hist_add();
    if (R.hist_unsaved && (R.battery == PW_BAT_EMPTY || seconds == 0)) hist_save();
    R.planned_s = seconds;
    R.slept_at_us = time_is_valid() ? epoch_us() : 0;
    R.panel_held = 1;
    R.magic = RTC_MAGIC;
    pb_log("power: sleeping for %u s after %lld ms awake", (unsigned)seconds, (long long)now_ms());
    vTaskDelay(pdMS_TO_TICKS(50));                        // let the log line out
    esp_wifi_stop();
    st7305_sleep();
    wait_release();
    if (!button_down()) esp_sleep_enable_ext1_wakeup_io((1ULL << PIN_KEY) | (1ULL << PIN_BOOT), ESP_EXT1_WAKEUP_ANY_LOW);
    if (seconds) esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
    esp_deep_sleep_start();
}

static uint32_t sleep_seconds(const config_t *c)
{
    return pw_sleep_seconds(time_is_valid() ? time(NULL) : 0, R.last_refresh, c->battery_minutes * 60, (pw_battery_t)R.battery);
}

void power_offline_run(void)
{
    config_t *c = heap_caps_malloc(sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    config_snapshot(c);
    if (s_run == PW_RUN_FACE) {
        if (!strcmp(c->key_action, "privacy")) config_set_privacy(!c->privacy);
        else {
            static const char *faces[] = { "balance", "goal", "deposit", "stats", "price" };
            int i = 0, nf = sizeof faces / sizeof faces[0];
            while (i < nf && strcmp(faces[i], c->face) != 0) i++;
            config_set_face(faces[(i + 1) % nf]);
        }
        config_snapshot(c);
    }
    go_to_sleep(c, sleep_seconds(c), RES_OFFLINE, true);
}

static bool has_liquid(const config_t *c)
{
    for (int i = 0; i < c->nsources; i++) if (!strcmp(c->sources[i].kind, "liquid")) return true;
    return false;
}

static void power_task(void *arg)
{
    config_t *c = heap_caps_malloc(sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    for (;;) {
        config_snapshot(c);
        bool sm = power_sleep_mode(c);
        s_usb = usb_serial_jtag_is_connected();
        set_notice(c, sm);
        if (sm) hist_add();                               // once per boot, when the clock is known
        // a forced refresh ("sleep N refresh") decides as a timer refresh on battery with the setting on
        pw_awake_t a = aw_get();
        pw_now_t n = { .sleep_mode = sm || s_forced, .usb = s_usb && !s_forced, .run = s_run, .now_ms = now_ms(), .window_ms = pw_awake_until(&a),
                       .cycle_done = sync_cycle_done(), .has_liquid = has_liquid(c), .busy = s_busy };
        if (pw_should_sleep(&n)) {
            uint8_t result = wake_result();
            if (s_run == PW_RUN_AWAKE && time_is_valid()) R.last_refresh = time(NULL);   // it kept refreshing while awake
            if (s_forced) {
                // after a forced refresh: a short sleep, then an awake wake (USB or the dashboard window) to read the record
                R.test = 1;
                go_to_sleep(c, 5, result, true);
            }
            go_to_sleep(c, sleep_seconds(c), result, true);
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void power_start(void)
{
    xTaskCreate(power_task, "power", 6144, NULL, 3, NULL);
}

/* ---------- the dashboard and Wi-Fi ---------- */
void power_activity(bool deliberate)
{
    taskENTER_CRITICAL(&s_aw_mux);
    // with a USB host there, nothing is limited (except on a forced refresh, which runs as on battery)
    bool counts = pw_awake_request(&s_aw, now_ms(), deliberate || (s_usb && !s_forced));
    taskEXIT_CRITICAL(&s_aw_mux);
    // someone is using the dashboard: draw as usual from now on. Not for a poll on a refresh wake, which ends
    // as if no page were open.
    if (counts && s_quiet) { s_quiet = false; ui_request(); }
}

void power_keep_awake(int minutes)
{
    taskENTER_CRITICAL(&s_aw_mux);
    pw_awake_keep(&s_aw, now_ms(), minutes);
    taskEXIT_CRITICAL(&s_aw_mux);
}

void power_busy(bool on) { s_busy = on; }

bool power_ap_hint(const char *ssid, uint8_t bssid[6], int *channel)
{
    if (s_run != PW_RUN_REFRESH || !R.ap_valid || strcmp(ssid, R.ap_ssid) != 0) return false;
    memcpy(bssid, R.ap_bssid, 6);
    *channel = R.ap_channel;
    return true;
}

void power_note_ap(const char *ssid, const uint8_t bssid[6], int channel, int rssi)
{
    strlcpy_safe(R.ap_ssid, ssid, sizeof R.ap_ssid);
    memcpy(R.ap_bssid, bssid, 6);
    R.ap_channel = (uint8_t)channel;
    R.ap_valid = channel > 0;
    R.connected = 1;
    R.rssi = (int8_t)rssi;
    if (!s_wifi_ms) s_wifi_ms = now_ms();
}

bool power_sntp_skip(void)
{
    return s_run == PW_RUN_REFRESH && time_is_valid() && R.last_sntp && time(NULL) - R.last_sntp < 24 * 3600;
}

void power_note_sntp(void) { R.last_sntp = time(NULL); }

/* ---------- report and console ---------- */
void power_state_json(cJSON *out)
{
    config_t *c = heap_caps_malloc(sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    pw_sample_t *lin = heap_caps_malloc(sizeof(pw_sample_t) * PW_HIST, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!c || !lin) { free(c); free(lin); return; }
    config_snapshot(c);
    int mv, pct;
    battery_read(&mv, &pct);
    power_report_t r = { .sleep_mode = power_sleep_mode(c), .usb = s_usb, .run = power_run_name(s_run), .wake = power_wake_name(s_wake),
                         .interval_minutes = c->battery_minutes, .mv = mv, .pct = pct, .level = (pw_battery_t)R.battery };
    pw_awake_t a = aw_get();
    int64_t now = now_ms(), until = pw_awake_until(&a), sleeps = pw_awake_sleeps_at(&a);
    if (until > now && time_is_valid()) r.awake_until = time(NULL) + (until - now) / 1000;
    if (r.sleep_mode && !s_usb && sleeps > now && time_is_valid()) r.sleeps_at = time(NULL) + (sleeps - now) / 1000;
    r.refresh_only = s_run == PW_RUN_REFRESH && a.refresh_wake;   // awake only to refresh: it sleeps once that is done
    if (r.sleep_mode && !s_usb && time_is_valid()) r.next_refresh = time(NULL) + sleep_seconds(c);
    r.nhist = hist_linear(lin);
    r.hist = lin;
    power_report_json(&r, out);
    free(lin);
    free(c);
}

void power_sleep_test(int seconds, bool refresh)
{
    if (seconds < 5) seconds = 5;
    config_t *c = heap_caps_malloc(sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    config_snapshot(c);
    R.test_seq = R.test_seq == 255 ? 1 : R.test_seq + 1;
    if (refresh)
        printf("@@OK test #%u: sleeping for %d s, then a refresh as on battery, then 5 s asleep and awake again; the USB port drops"
               " and comes back twice\n", R.test_seq, seconds);
    else printf("@@OK test #%u: sleeping for %d s; the USB port drops now and comes back after the wake\n", R.test_seq, seconds);
    fflush(stdout);
    R.test = refresh ? 2 : 1;
    go_to_sleep(c, (uint32_t)seconds, RES_TEST, true);
}

void power_print_log(void)
{
    printf("@@LOG last %d wakes, oldest first (time, wake, this wake did, slept s / planned s, battery mV, Wi-Fi joined ms, first picture ms,"
           " awake ms, wallets checked, result)\n", R.log_n);
    for (int i = 0; i < R.log_n; i++) {
        const pw_log_t *e = &R.log[(R.log_head + PW_LOG - R.log_n + i) % PW_LOG];
        char t[16] = "--:--", wallets[48] = "", tag[40] = "";
        if (e->t) fmt_clock(e->t, false, t, sizeof t);
        if (e->run == PW_RUN_REFRESH || e->run == PW_RUN_AWAKE)
            snprintf(wallets, sizeof wallets, "  wallets %u ok %u failed %u not checked", e->ok, e->failed, e->unchecked);
        if (e->forced) snprintf(tag, sizeof tag, "  (forced refresh, test #%u)", e->test);
        else if (e->test) snprintf(tag, sizeof tag, "  (test #%u)", e->test);
        printf("@@LOG %s %-11s %-7s slept %u/%u  %u mV  wifi %u ms  first picture %u ms  awake %u ms%s  %s%s\n", t,
               power_wake_name((pw_wake_t)e->wake), power_run_name((pw_run_t)e->run), (unsigned)e->slept_s, (unsigned)e->planned_s, e->mv,
               (unsigned)e->wifi_ms, (unsigned)e->first_draw_ms, (unsigned)e->awake_ms, wallets,
               e->result < sizeof RES_NAMES / sizeof RES_NAMES[0] ? RES_NAMES[e->result] : "?", tag);
    }
    char ended[40] = "";
    if (s_woke_test) snprintf(ended, sizeof ended, "%s test #%u", s_forced ? ", forced refresh," : ", after", s_woke_test);
    printf("@@LOG now: woke (%s%s) after %u s asleep, battery %d mV, this wake: %s, awake %lld ms, %d battery readings kept\n",
           power_wake_name(s_wake), ended, (unsigned)s_slept_s, s_mv, power_run_name(s_run), (long long)now_ms(), R.hist_n);
    // a copy under the log's lock: this wake may be adding lines as it prints
    char *lines = heap_caps_malloc(PW_LINES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!lines) return;
    pb_log_lock();
    int len = R.lines_len, dropped = R.lines_dropped;
    memcpy(lines, R.lines, len);
    pb_log_unlock();
    if (len) {
        printf("@@LINE the log of the last %s wake (%s%s), ms since it woke%s:\n", power_run_name((pw_run_t)R.lines_run),
               power_wake_name((pw_wake_t)R.lines_wake), R.lines_forced ? ", forced" : "", dropped ? ", oldest lines dropped to fit" : "");
        int start = 0;
        for (int i = 0; i < len; i++)
            if (lines[i] == '\n') { printf("@@LINE %.*s\n", i - start, lines + start); start = i + 1; }
    }
    free(lines);
}
