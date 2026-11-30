// Sleeping between refreshes (0.5.0): what is kept through deep sleep. The first run checks the wallets against
// the stand-in mempool and draws every face, then keeps the settings flash and the RTC snapshot in files and
// starts itself again: a fresh process, as after a wake. That one restores the snapshot and draws every face
// again before checking anything, which must give the same pixels; then a refresh must need no address
// derivation (the address cache came through in flash) and a failing wallet must keep its numbers.
// Usage: test_sleep MOCK_URL DIR        (runs itself again with "wake")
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
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <curl/curl.h>

int host_verbose;
bool host_nvs_save(const char *path);
bool host_nvs_load(const char *path);

#define BIP84 "wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyh"
#define TR_ADDR "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr"   // BIP86 test vector
#define P2PKH "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA"                                    // BIP44 test vector

static const char *MOCK, *DIR;
static uint8_t s_px[400 * 300];
void st7305_show(const uint8_t *px, int w, int h, bool flip, bool invert) { (void)flip; (void)invert; memcpy(s_px, px, (size_t)w * h); }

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

static void mock(const char *path)
{
    char url[600];
    snprintf(url, sizeof url, "%s%s", MOCK, path);
    CURL *h = curl_easy_init();
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, (size_t (*)(char *, size_t, size_t, void *))fwrite);
    FILE *null = fopen("/dev/null", "w");
    curl_easy_setopt(h, CURLOPT_WRITEDATA, null);
    curl_easy_perform(h);
    curl_easy_cleanup(h);
    fclose(null);
}

static const char *FACES[] = { "balance", "goal", "deposit", "stats", "price" };

// Draws every face, with and without privacy, into DIR/<tag>-<face>[-priv].raw, or compares with those files.
static int draw_all(const char *tag, bool compare)
{
    config_t c;
    app_state_t *s = calloc(1, sizeof *s);
    net_info_t n = { .connected = true, .rssi = -60 };
    strcpy(n.hostname, "piggybank");
    int differ = 0;
    for (int pv = 0; pv < 2; pv++)
        for (int f = 0; f < 5; f++) {
            config_snapshot(&c);
            strcpy(c.face, FACES[f]);
            c.privacy = pv;
            sync_get(s);
            faces_render(&c, s, &n, 82);
            char path[600];
            snprintf(path, sizeof path, "%s/%s-%s%s.raw", DIR, tag, FACES[f], pv ? "-priv" : "");
            if (!compare) {
                FILE *o = fopen(path, "wb");
                fwrite(s_px, 1, sizeof s_px, o);
                fclose(o);
            } else {
                uint8_t *was = malloc(sizeof s_px);
                FILE *i = fopen(path, "rb");
                size_t got = i ? fread(was, 1, sizeof s_px, i) : 0;
                if (i) fclose(i);
                if (got != sizeof s_px || memcmp(was, s_px, sizeof s_px)) { differ++; printf("  %s differs\n", path); }
                free(was);
            }
        }
    free(s);
    return differ;
}

static void totals(sync_totals_t *t)
{
    config_t c;
    app_state_t *s = calloc(1, sizeof *s);
    config_snapshot(&c);
    sync_get(s);
    sync_totals(&c, s, t);
    free(s);
}

int main(int argc, char **argv)
{
    MOCK = argc > 1 ? argv[1] : "http://127.0.0.1:18766";
    DIR = argc > 2 ? argv[2] : ".";
    bool wake = argc > 3 && !strcmp(argv[3], "wake");
    char nvsf[600], snapf[600];
    snprintf(nvsf, sizeof nvsf, "%s/flash.bin", DIR);
    snprintf(snapf, sizeof snapf, "%s/rtc-snapshot.bin", DIR);
    setenv("TZ", "UTC0", 1);
    gfx_init();
    btc_init();
    liquid_init();

    if (!wake) {
        /* ---------- before the sleep ---------- */
        nvs_flash_erase();
        config_init();
        lsync_init();
        sync_init();
        mock("/mock/reset");
        post("{\"mempool\":{\"url\":\"%s\",\"fiat\":\"USD\"},\"device\":{\"power\":\"battery\",\"sleep\":true}}", MOCK);
        post("{\"source_add\":{\"label\":\"Savings\",\"text\":\"%s\"}}", BIP84);
        post("{\"source_add\":{\"label\":\"Taproot coins\",\"text\":\"%s\"}}", TR_ADDR);
        post("{\"source_add\":{\"label\":\"Old address\",\"text\":\"%s\"}}", P2PKH);
        post("{\"wallet\":{\"goal_enabled\":true,\"goal_sats\":5000000},\"display\":{\"unit\":\"USD\"}}");
        CHECK("before: nothing checked yet, so not done", !sync_cycle_done(), "");
        sync_step(true);
        CHECK("before: every wallet and the price checked: the refresh is done", sync_cycle_done(), "");
        sync_totals_t t;
        totals(&t);
        CHECK("before: the totals (2,149,458 sats over three wallets)", t.confirmed == 1837113 + 300000 + 12345 && t.counted == 3, "conf=%lld", (long long)t.confirmed);
        int derived = sync_derive_count();
        CHECK("before: the descriptor's addresses were derived", derived >= 43, "derived %d", derived);
        CHECK("before: drew 10 pictures", draw_all("before", false) == 0, "");
        // a refresh cut short: the wallet being checked keeps its numbers, marked not updated
        app_state_t *s = calloc(1, sizeof *s);
        sync_get(s);
        int k = 0;
        while (k < MAX_SOURCES && !s->src[k].id) k++;
        s->src[k].status = SS_SYNCING;
        s->status = ST_SYNCING;
        sync_settle(s);
        CHECK("settle: a wallet still being checked becomes 'not updated', with its numbers", s->src[k].status == SS_STALE && s->src[k].have_data &&
              s->status == ST_PARTIAL && s->error[0], "status %d overall %d", s->src[k].status, s->status);
        free(s);
        sync_snap_t snap;
        sync_snapshot(&snap);
        CHECK("snapshot: three wallets, small enough for RTC memory", snap.nsrc == 3 && sizeof snap < 2200, "n=%d size=%zu", snap.nsrc, sizeof snap);
        FILE *o = fopen(snapf, "wb");
        fwrite(&snap, 1, sizeof snap, o);
        fclose(o);
        CHECK("the flash and the snapshot written for the wake", host_nvs_save(nvsf), "");
        printf("before: %d passed, %d failed; waking up in a fresh process\n", g_pass, g_fail);
        fflush(stdout);
        if (g_fail) return 1;
        char *args[] = { argv[0], (char *)MOCK, (char *)DIR, "wake", NULL };
        execv(argv[0], args);
        perror("execv");
        return 1;
    }

    /* ---------- after the wake: a fresh process ---------- */
    CHECK("wake: the flash read back", host_nvs_load(nvsf), "");
    config_init();
    lsync_init();
    sync_snap_t snap;
    FILE *i = fopen(snapf, "rb");
    size_t got = i ? fread(&snap, 1, sizeof snap, i) : 0;
    if (i) fclose(i);
    CHECK("wake: the snapshot read back", got == sizeof snap, "");
    sync_prepare();
    sync_restore(&snap);
    sync_totals_t t;
    totals(&t);
    CHECK("wake: the totals are back before anything is checked", t.confirmed == 1837113 + 300000 + 12345 && t.counted == 3, "conf=%lld counted=%d",
          (long long)t.confirmed, t.counted);
    int differ = draw_all("before", true);
    CHECK("wake: every face, with and without privacy, draws the same pixels as before the sleep (10 pictures)", differ == 0, "%d differ", differ);
    CHECK("wake: not checked yet, so the refresh is not done", !sync_cycle_done(), "");
    sync_init();
    mock("/mock/reset");
    sync_step(true);
    CHECK("wake: the refresh is done", sync_cycle_done(), "");
    CHECK("wake: no address derived again: they came through in flash", sync_derive_count() == 0, "derived %d", sync_derive_count());
    totals(&t);
    CHECK("wake: the same totals after the refresh", t.confirmed == 1837113 + 300000 + 12345 && t.counted == 3 && t.failing == 0, "conf=%lld", (long long)t.confirmed);
    differ = draw_all("before", true);
    CHECK("wake: and the same pictures after it (nothing changed on the server)", differ == 0, "%d differ", differ);
    // the next refresh: the taproot address cannot be checked; its numbers stay
    char path[200];
    snprintf(path, sizeof path, "/mock/fail?addr=%s&code=500", TR_ADDR);
    mock(path);
    sync_step(true);
    totals(&t);
    CHECK("wake: a wallet that fails keeps its numbers in the total, marked not updated", t.confirmed == 1837113 + 300000 + 12345 && t.failing == 1,
          "conf=%lld failing=%d", (long long)t.confirmed, t.failing);
    mock("/mock/reset");
    return SUMMARY("sleep");
}
