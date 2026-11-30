// A refresh wake on battery with one Liquid wallet and nothing else (0.5.1). The first run checks the wallet
// against the stand-in Elements node and keeps the flash and the RTC snapshot in files, then starts itself
// again as a fresh process, as after a timer wake, and restores the snapshot. From there the refresh must not
// count as done:
//   - before the sync task has looked at anything,
//   - while the sources are still being brought in line with the settings (asked from inside that step),
//   - before Wi-Fi has connected,
//   - while the node is still scanning (it takes 3 s here),
// and only once the Liquid result is in. A wake cut short, with Wi-Fi or without, must show the wallet on the
// panel as not updated, not as freshly checked; a wake that finished shows it as updated.
// Built with -DSYNC_TEST_HOOKS -DGFX_RECORD (and -DHAVE_CYCLE_INFO from 0.5.1 on).
// Usage: test_refresh MEMPOOL_URL ELEMENTS_URL FIXTURE.json DIR
#include "check.h"
#include "config.h"
#include "sync.h"
#include "faces.h"
#include "gfx.h"
#include "net.h"
#include "btc.h"
#include "liquid.h"
#include "lsync.h"
#include "nvs_flash.h"
#include "util.h"
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/time.h>
#include <curl/curl.h>

int host_verbose;
extern bool host_net_connected, host_net_joining;
bool host_nvs_save(const char *path);
bool host_nvs_load(const char *path);
extern void (*sync_test_hook)(void);

static const char *MEMPOOL, *ELEMENTS, *FIX, *DIR;
void st7305_show(const uint8_t *px, int w, int h, bool flip, bool invert) { (void)px; (void)w; (void)h; (void)flip; (void)invert; }
static char wallet[600];

static size_t sink(char *p, size_t a, size_t b, void *ud) { (void)p; (void)ud; return a * b; }
static void get(const char *base, const char *path)
{
    char url[600];
    snprintf(url, sizeof url, "%s%s", base, path);
    CURL *h = curl_easy_init();
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, sink);
    curl_easy_perform(h);
    curl_easy_cleanup(h);
}
static void post(const char *fmt, ...)
{
    char buf[2048], err[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    cJSON *j = cJSON_Parse(buf);
    config_change_t ch;
    if (!config_apply_json(j, err, sizeof err, &ch)) printf("  (refused: %s)\n", err);
    cJSON_Delete(j);
}
static double now_s(void) { struct timeval tv; gettimeofday(&tv, NULL); return tv.tv_sec + tv.tv_usec / 1e6; }

static const src_state_t *liquid_result(app_state_t *s)
{
    config_t c;
    config_snapshot(&c);
    sync_get(s);
    return c.nsources ? sync_result(&c, s, 0) : NULL;
}

static int s_hook_calls, s_hook_said_done;
static void hook(void) { s_hook_calls++; if (sync_cycle_done()) s_hook_said_done++; }

// The panel: the state as it is now (settled first, as go_to_sleep() leaves it, when settle), drawn with Wi-Fi
// as it is now. s_foot: the bottom bar's left and right text.
static char s_foot[2][100];
static void draw_state(app_state_t *s, bool connected, bool settle)
{
    config_t c;
    config_snapshot(&c);
    bool was = host_net_connected;
    host_net_connected = connected;                       // what net_get_info() says to sync_settle()
    sync_get(s);
    if (settle) sync_settle(s);
    host_net_connected = was;
    net_info_t n = { .connected = connected, .rssi = -60 };
    strcpy(n.hostname, "piggybank");
    faces_render(&c, s, &n, 80);
    // the bottom bar: the text items drawn in its last 26 rows
    s_foot[0][0] = s_foot[1][0] = 0;
    for (int i = 0; i < gfx_nitems; i++)
        if (gfx_items[i].kind == GI_TEXT && gfx_items[i].y1 > gfx_h() - 26) {
            int side = gfx_items[i].x0 > gfx_w() / 2;
            if (!s_foot[side][0]) strlcpy_safe(s_foot[side], gfx_items[i].s, sizeof s_foot[side]);
        }
}
static void last_picture(app_state_t *s, bool connected) { draw_state(s, connected, true); }
// some text drawn on the panel contains this
static bool drew(const char *needle)
{
    for (int i = 0; i < gfx_nitems; i++) if (gfx_items[i].kind == GI_TEXT && strstr(gfx_items[i].s, needle)) return true;
    return false;
}
#ifdef ST_IS_TRYING
// what a sleep now would keep: the state settled as go_to_sleep() does, and also unsettled (sync_snapshot_of's own guard)
static bool kept_trying(app_state_t *s)
{
    sync_snap_t *k = calloc(1, sizeof *k);
    sync_get(s);
    sync_snapshot_of(s, k);
    bool bad = ST_IS_TRYING(k->status) && k->status != ST_STARTING;
    sync_settle(s);
    sync_snapshot_of(s, k);
    bad |= ST_IS_TRYING(k->status);
    free(k);
    return bad;
}
#endif

int main(int argc, char **argv)
{
    MEMPOOL = argv[1]; ELEMENTS = argv[2]; FIX = argv[3]; DIR = argv[4];
    bool wake = argc > 5 && !strcmp(argv[5], "wake");
    char nvsf[600], snapf[600];
    snprintf(nvsf, sizeof nvsf, "%s/flash.bin", DIR);
    snprintf(snapf, sizeof snapf, "%s/rtc-snapshot.bin", DIR);
    FILE *ff = fopen(FIX, "rb");
    static char fx[400000];
    fx[fread(fx, 1, sizeof fx - 1, ff)] = 0;
    fclose(ff);
    cJSON *fj = cJSON_Parse(fx);
    snprintf(wallet, sizeof wallet, "%s", cJSON_GetObjectItem(fj, "descriptor")->valuestring);
    cJSON_Delete(fj);
    setenv("TZ", "UTC0", 1);
    gfx_init();
    btc_init();
    liquid_init();
    app_state_t *s = calloc(1, sizeof *s);

    if (!wake) {
        /* ---------- before the sleep: one Liquid wallet, checked ---------- */
        nvs_flash_erase();
        config_init();
        lsync_init();
        sync_init();
        get(ELEMENTS, "/mock/reset");
        get(MEMPOOL, "/mock/reset");
        post("{\"mempool\":{\"url\":\"%s\",\"fiat\":\"USD\"},\"liquid\":{\"url\":\"%s\",\"rpc_user\":\"piggy\",\"rpc_pass\":\"liquid-secret\"},"
             "\"device\":{\"power\":\"battery\",\"sleep\":true,\"battery_minutes\":30},\"display\":{\"key_action\":\"refresh\"}}", MEMPOOL, ELEMENTS);
        post("{\"source_add\":{\"label\":\"Liquid\",\"text\":\"%s\"}}", wallet);
#ifdef ST_IS_TRYING
        // 0.5.2: a cold start (nothing remembered) reads "connecting", then "checking"; a failure only once it failed
        host_net_connected = false; host_net_joining = true;
        sync_step(true);
        draw_state(s, false, false);
        CHECK("cold start, Wi-Fi still joining: connecting, not offline", s->status == ST_CONNECTING && !s->have_data, "status %s",
              sync_status_name(s->status));
        CHECK("  the screen: FIRST SYNC, the bottom bar CONNECTING TO WI-FI, nothing failed", drew("FIRST SYNC") && !strcmp(s_foot[0], "CONNECTING TO WI-FI") &&
              !drew("UNREACHABLE") && !drew("NO WI-FI") && !drew("CANNOT"), "bar \"%s\"", s_foot[0]);
        CHECK("  a sleep now would keep no trying state", !kept_trying(s), "");
        host_net_joining = false;                                // the join failed (the time limit, or four tries)
        sync_step(false);
        draw_state(s, false, false);
        CHECK("cold start, Wi-Fi failed: offline, NO WI-FI on the screen (not CANNOT REACH NODE)", s->status == ST_OFFLINE && drew("NO WI-FI") &&
              !drew("CANNOT REACH"), "status %s bar \"%s\"", sync_status_name(s->status), s_foot[0]);
        host_net_connected = true;
        get(ELEMENTS, "/mock/set?delay=1500");
        sync_step(true);
        draw_state(s, true, false);
        CHECK("cold start, Wi-Fi up, the node scanning: refreshing, FIRST SYNC, CONNECTING TO NODE", s->status == ST_REFRESHING && drew("FIRST SYNC") &&
              !strcmp(s_foot[0], "CONNECTING TO NODE") && !drew("UNREACHABLE"), "status %s bar \"%s\"", sync_status_name(s->status), s_foot[0]);
        CHECK("  a sleep now would keep no trying state", !kept_trying(s), "");
#endif
        double t0 = now_s();
        sync_step(true);
        while (now_s() - t0 < 60) {
            const src_state_t *r = liquid_result(s);
            if (r && r->status == SS_OK && !lsync_busy()) break;
            usleep(50000);
            sync_step(false);
        }
        const src_state_t *r = liquid_result(s);
        CHECK("before: the Liquid wallet checked", r && r->status == SS_OK && r->have_data, "status=%d", r ? r->status : -1);
        sync_snap_t snap;
        sync_snapshot(&snap);
        FILE *o = fopen(snapf, "wb");
        fwrite(&snap, 1, sizeof snap, o);
        fclose(o);
        host_nvs_save(nvsf);
        printf("before: %d passed, %d failed; the timer wake, in a fresh process\n", g_pass, g_fail);
        fflush(stdout);
        if (g_fail) return 1;
        char *args[] = { argv[0], (char *)MEMPOOL, (char *)ELEMENTS, (char *)FIX, (char *)DIR, "wake", NULL };
        execv(argv[0], args);
        perror("execv");
        return 1;
    }

    /* ---------- the timer wake: a fresh process with the snapshot restored ---------- */
    host_nvs_load(nvsf);
    config_init();
    lsync_init();
    sync_snap_t snap;
    FILE *i = fopen(snapf, "rb");
    if (!i || fread(&snap, 1, sizeof snap, i) != sizeof snap) { printf("no snapshot\n"); return 1; }
    fclose(i);
    sync_prepare();
    sync_restore(&snap);
    time_t restored_good = liquid_result(s)->last_good;
    CHECK("wake: nothing looked at yet: not done", !sync_cycle_done(), "");
    sync_init();                                          // app_main starts the sync task; its first pass has not run
    CHECK("wake: the sync task started, its first pass not finished: not done", !sync_cycle_done(), "");
#ifdef ST_IS_TRYING
    // 0.5.2: drawn straight away (a wake with USB attached draws at once): connecting, the remembered numbers kept
    draw_state(s, false, false);
    CHECK("wake, before the first pass: connecting with the remembered numbers, LAST <time>", s->status == ST_CONNECTING && s->have_data &&
          !strcmp(s_foot[0], "CONNECTING TO WI-FI") && !strncmp(s_foot[1], "LAST ", 5) && !drew("FIRST SYNC"), "status %s bar \"%s\" | \"%s\"",
          sync_status_name(s->status), s_foot[0], s_foot[1]);
#endif

    // a wake cut short right away (the 0.5.0 symptom): the remembered wallet must not show as freshly checked
    config_t c;
    config_snapshot(&c);
    last_picture(s, true);
    const src_state_t *rs = sync_result(&c, s, 0);
    CHECK("cut short before anything was checked: the wallet shows as not updated, and the device not as all fine",
          rs && rs->status == SS_STALE && rs->have_data && s->status != ST_OK, "source status %d, overall %d", rs ? rs->status : -1, s->status);
    CHECK("  the panel's bottom bar says so: \"LIQUID NOT UPDATED\", \"LAST <time>\"",
          strstr(s_foot[0], "NOT UPDATED") && !strncmp(s_foot[1], "LAST ", 5), "bar: \"%s\" | \"%s\"", s_foot[0], s_foot[1]);
    last_picture(s, false);
    CHECK("  cut short without Wi-Fi: \"NO WI-FI\", \"LAST <time>\"", !strcmp(s_foot[0], "NO WI-FI") && !strncmp(s_foot[1], "LAST ", 5),
          "bar: \"%s\" | \"%s\"", s_foot[0], s_foot[1]);

    // asked while the sources are being brought in line with the settings
    sync_test_hook = hook;
    host_net_connected = false;
    host_net_joining = true;                              // Wi-Fi on its first try
    sync_step(true);
    sync_test_hook = NULL;
    CHECK("asked while the settings were being read (before the wallet was prepared): not done", s_hook_calls > 0 && s_hook_said_done == 0,
          "asked %d times, said done %d times", s_hook_calls, s_hook_said_done);
    CHECK("Wi-Fi not connected yet: not done", !sync_cycle_done(), "");
    sync_step(false);
    CHECK("  still not connected after another pass: not done", !sync_cycle_done(), "");
#ifdef ST_IS_TRYING
    draw_state(s, false, false);
    CHECK("  joining: CONNECTING TO WI-FI, LAST <time>; not NO WI-FI, not UNREACHABLE", s->status == ST_CONNECTING && !strcmp(s_foot[0], "CONNECTING TO WI-FI") &&
          !strncmp(s_foot[1], "LAST ", 5) && !drew("NO WI-FI") && !drew("UNREACHABLE"), "status %s bar \"%s\" | \"%s\"", sync_status_name(s->status), s_foot[0], s_foot[1]);
    CHECK("  a sleep now would keep no trying state (it would say NO WI-FI)", !kept_trying(s) && (last_picture(s, false), !strcmp(s_foot[0], "NO WI-FI")), "");
    host_net_joining = false;                             // the join failed
    sync_step(false);
    draw_state(s, false, false);
    CHECK("  the join failed: offline, NO WI-FI, LAST <time>", s->status == ST_OFFLINE && !strcmp(s_foot[0], "NO WI-FI") && !strncmp(s_foot[1], "LAST ", 5),
          "status %s bar \"%s\" | \"%s\"", sync_status_name(s->status), s_foot[0], s_foot[1]);
    CHECK("  still not done", !sync_cycle_done(), "");
#endif

    // Wi-Fi up; the node takes 3 s to scan
    get(ELEMENTS, "/mock/set?delay=3000");
    host_net_connected = true;
    double t0 = now_s(), done_at = 0;
    int polls = 0, early = 0, mid_ok = -1;
    sync_step(true);
#ifdef ST_IS_TRYING
    draw_state(s, true, false);
    CHECK("Wi-Fi up, the node scanning: refreshing, REFRESHING, LAST <time>; nothing unreachable", s->status == ST_REFRESHING &&
          !strcmp(s_foot[0], "REFRESHING") && !strncmp(s_foot[1], "LAST ", 5) && !drew("UNREACHABLE") && !drew("NO WI-FI"), "status %s bar \"%s\" | \"%s\"",
          sync_status_name(s->status), s_foot[0], s_foot[1]);
    CHECK("  a sleep now would keep no trying state", !kept_trying(s), "");
#endif
    while (now_s() - t0 < 30) {
        bool d = sync_cycle_done();
        polls++;
        if (d) {
            // done: the Liquid result must be in already
            const src_state_t *r = liquid_result(s);
            if (!(r && (r->status == SS_OK || r->status == SS_STALE || r->status == SS_FAILED) && !lsync_busy() && r->last_good >= restored_good)) early++;
            done_at = now_s() - t0;
            break;
        }
        if (mid_ok < 0 && now_s() - t0 > 1.0) {
            // the time limit in the middle of the scan
            app_state_t *m = calloc(1, sizeof *m);
            last_picture(m, true);
            const src_state_t *r = sync_result(&c, m, 0);
            mid_ok = r && r->status == SS_STALE && r->have_data && m->status == ST_PARTIAL && strstr(s_foot[0], "NOT UPDATED");
            free(m);
        }
        usleep(50000);
        sync_step(false);
    }
    const src_state_t *r = liquid_result(s);
    CHECK("  cut in the middle of the scan: not updated on the panel", mid_ok == 1, "bar: \"%s\" | \"%s\"", s_foot[0], s_foot[1]);
    CHECK("node scanning for 3 s: not done until the Liquid result is in", early == 0 && done_at >= 2.9, "done after %.2f s, early %d, polls %d",
          done_at, early, polls);
    CHECK("  and then done, with a fresh result", sync_cycle_done() && r && r->status == SS_OK && r->last_good >= restored_good,
          "status %d", r ? r->status : -1);
    last_picture(s, true);
    r = sync_result(&c, s, 0);
    CHECK("  the last picture: the wallet up to date, \"UPDATED <time>\"", r && r->status == SS_OK && s->status == ST_OK && !strncmp(s_foot[1], "UPDATED ", 8),
          "source %d, overall %d, bar: \"%s\" | \"%s\"", r ? r->status : -1, s->status, s_foot[0], s_foot[1]);
#ifdef HAVE_CYCLE_INFO
    sync_cycle_t cy;
    sync_cycle_info(&cy);
    CHECK("  the counts for the log: 1 checked ok, none failed, none left", cy.usable == 1 && cy.ok == 1 && cy.failed == 0 && cy.unchecked == 0 && cy.running == 0,
          "usable %d ok %d failed %d unchecked %d running %d", cy.usable, cy.ok, cy.failed, cy.unchecked, cy.running);
#endif
#ifdef ST_IS_TRYING
    // the node failing: the existing wording, once it has failed
    post("{\"liquid\":{\"url\":\"http://127.0.0.1:9\"}}");
    t0 = now_s();
    sync_step(true);
    while (now_s() - t0 < 30) {
        r = liquid_result(s);
        if (r && r->status == SS_STALE && !lsync_busy()) break;
        usleep(50000);
        sync_step(false);
    }
    draw_state(s, true, false);
    CHECK("the Liquid node failing: LIQUID NODE UNREACHABLE, LAST <time>", s->status == ST_OFFLINE && !strcmp(s_foot[0], "LIQUID NODE UNREACHABLE") &&
          !strncmp(s_foot[1], "LAST ", 5), "status %s bar \"%s\" | \"%s\"", sync_status_name(s->status), s_foot[0], s_foot[1]);
    post("{\"liquid\":{\"url\":\"%s\"}}", ELEMENTS);
#endif
#ifdef HAVE_CYCLE_INFO
    // no source left to check: done as soon as that is known
    post("{\"source_remove\":{\"id\":%d}}", c.sources[0].id);
    sync_step(false);
    sync_cycle_info(&cy);
    CHECK("no wallet left to check: done, with nothing counted", cy.done && cy.known && cy.usable == 0, "done %d usable %d", cy.done, cy.usable);
#endif
    get(ELEMENTS, "/mock/reset");
    return SUMMARY("refresh wake");
}
