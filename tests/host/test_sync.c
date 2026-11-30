// The sync against the stand-in mempool server (mock_mempool.py): several sources with exact totals, one
// source failing, per-source rescans, the server going away, and a change arriving in the middle of a scan.
#include "check.h"
#include "config.h"
#include "sync.h"
#include "nvs_flash.h"
#include "liquid.h"
#include "lsync.h"
#include "esp_timer.h"
#include <stdlib.h>
#include <stdarg.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/time.h>
#include <curl/curl.h>

extern int host_verbose;
extern bool host_net_connected;

// Public test vectors only (BIP84 "abandon ... about" wallet, BIP86/BIP44 addresses, BIP173, ELIP-150 vector 6) and
// made-up addresses from fixed byte patterns. None of them is a real wallet.
#define BIP84 "wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyh"
#define ELIP150 "ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/<0;1>/*))#lpjmtgvt"
#define TR_ADDR "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr"
#define P2PKH "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA"
#define TESTNET "tb1qw508d6qejxtdg4y5r3zarvary0c5xw7kxpjzsx"
#define UNUSED "bc1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5fcj4z3"
#define UNUSED2 "16L5yRNPTuciSgXGHqYwn9N6NeoKqopAu"

static const char *MOCK;
static config_t c;
static app_state_t *s;
static sync_totals_t t;
static config_change_t ch;
static char err[200];

static size_t sink(char *p, size_t a, size_t b, void *ud)
{
    char *buf = ud;
    size_t have = strlen(buf), n = a * b;
    if (have + n < 8191) { memcpy(buf + have, p, n); buf[have + n] = 0; }
    return n;
}
static char *mock(const char *fmt, ...)
{
    static char body[8192];
    char path[512], url[640];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(path, sizeof path, fmt, ap);
    va_end(ap);
    snprintf(url, sizeof url, "%s%s", MOCK, path);
    body[0] = 0;
    CURL *h = curl_easy_init();
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, sink);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, body);
    curl_easy_perform(h);
    curl_easy_cleanup(h);
    return body;
}
// Address lookups since the last reset: for one address, or all of them (NULL).
static int hits(const char *addr)
{
    cJSON *j = cJSON_Parse(mock("/mock/hits"));
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, j) {
        if (strstr(it->string, "/utxo")) continue;
        if (!addr || !strcmp(it->string, addr)) n += it->valueint;
    }
    cJSON_Delete(j);
    return n;
}

// Price lookups (/v1/prices) since the last reset or clearhits.
static int price_hits(void)
{
    cJSON *j = cJSON_Parse(mock("/mock/pricehits"));
    int n = cJSON_GetObjectItem(j, "n") ? cJSON_GetObjectItem(j, "n")->valueint : -1;
    cJSON_Delete(j);
    return n;
}

static bool post(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    cJSON *j = cJSON_Parse(buf);
    bool ok = config_apply_json(j, err, sizeof err, &ch);
    cJSON_Delete(j);
    if (!ok) printf("  (refused: %s)\n", err);
    return ok;
}

static void look(void)
{
    config_snapshot(&c);
    sync_get(s);
    sync_totals(&c, s, &t);
}
static const src_state_t *R(int id)
{
    for (int i = 0; i < c.nsources; i++) if (c.sources[i].id == id) return sync_result(&c, s, i);
    return NULL;
}
static const char *st(int id) { const src_state_t *r = R(id); return r ? sync_source_status_name(r->status) : "none"; }
static double now_s(void) { struct timeval tv; gettimeofday(&tv, NULL); return tv.tv_sec + tv.tv_usec / 1e6; }

static uint32_t g_wait;
static void *step_thread(void *arg) { g_wait = sync_step(arg != NULL); return NULL; }

int main(int argc, char **argv)
{
    MOCK = argc > 1 ? argv[1] : "http://127.0.0.1:18766";
    host_verbose = getenv("VERBOSE") != NULL;
    s = calloc(1, sizeof *s);
    nvs_flash_erase();
    btc_init();
    liquid_init();
    config_init();
    lsync_init();
    sync_init();
    mock("/mock/reset");

    post("{\"mempool\":{\"url\":\"%s\",\"fiat\":\"USD\"}}", MOCK);
    post("{\"source_add\":{\"label\":\"Savings\",\"text\":\"%s\"}}", BIP84);       // id 1
    post("{\"source_add\":{\"label\":\"Taproot coins\",\"text\":\"%s\"}}", TR_ADDR); // id 2
    post("{\"source_add\":{\"label\":\"Testnet\",\"text\":\"%s\"}}", TESTNET);       // id 3
    post("{\"source_add\":{\"label\":\"Liquid\",\"text\":\"%s\"}}", ELIP150);        // id 4
    post("{\"source_add\":{\"label\":\"Old address\",\"text\":\"%s\"}}", P2PKH);     // id 5

    /* ---------- first pass: every source, exact numbers ---------- */
    uint32_t wait = sync_step(true);
    look();
    const src_state_t *a = R(1);
    CHECK("descriptor: ok", a && a->status == SS_OK, "status=%s err=%s", st(1), a ? a->error : "");
    CHECK("descriptor: 1,837,113 confirmed, 50,000 unconfirmed", a && a->confirmed == 1837113 && a->pending == 50000, "conf=%lld pend=%lld",
          a ? (long long)a->confirmed : 0, a ? (long long)a->pending : 0);
    CHECK("descriptor: 43 addresses checked (gap 20 on both chains), 3 used", a && a->checked == 43 && a->used == 3, "checked=%d used=%d", a ? a->checked : 0, a ? a->used : 0);
    CHECK("descriptor: 4 confirmed coins, 1 unconfirmed, 5 listed", a && a->coins_confirmed == 4 && a->coins_pending == 1 && a->ncoins == 5,
          "cc=%d cp=%d n=%d", a ? a->coins_confirmed : 0, a ? a->coins_pending : 0, a ? a->ncoins : 0);
    CHECK("descriptor: next deposit address is receive #2", a && a->next_idx == 2 && !strncmp(a->next_addr, "bc1q", 4), "idx=%d addr=%s", a ? a->next_idx : 0, a ? a->next_addr : "");
    const src_state_t *b = R(2);
    CHECK("taproot address: 300,000", b && b->status == SS_OK && b->confirmed == 300000 && b->pending == 0 && b->checked == 1 && b->used == 1, "status=%s", st(2));
    CHECK("taproot address: deposit address is itself", b && !strcmp(b->next_addr, TR_ADDR) && b->next_idx == -1, "addr=%s", b ? b->next_addr : "");
    const src_state_t *tn = R(3);
    CHECK("testnet address: asked the testnet4 server (tip 112,233)", tn && tn->status == SS_OK && tn->tip == 112233 && tn->confirmed == 70000 && tn->pending == 5000,
          "status=%s err=%s tip=%d", st(3), tn ? tn->error : "", tn ? tn->tip : 0);
    const src_state_t *lq = R(4);
    CHECK("Liquid with no Liquid node set: not counted, says where to add it", lq && lq->status == SS_UNSUPPORTED && strstr(lq->error, "Add your Liquid node on the Mempool tab") && !lq->have_data && lq->why == WHY_LQ_NOT_SET &&
          !strncmp(lq->check_addr[0], "lq1", 3) && !strncmp(lq->next_addr, "lq1", 3),
          "status=%s err=%s", st(4), lq ? lq->error : "");
    CHECK("legacy address: 12,345", R(5) && R(5)->status == SS_OK && R(5)->confirmed == 12345, "status=%s", st(5));
    CHECK("totals: 2,219,458 confirmed + 55,000 unconfirmed over 4 sources", t.confirmed == 2219458 && t.pending == 55000 && t.counted == 4 && t.failing == 0,
          "conf=%lld pend=%lld counted=%d failing=%d", (long long)t.confirmed, (long long)t.pending, t.counted, t.failing);
    CHECK("totals: coins 7 confirmed + 2 unconfirmed, 46 addresses checked (43 + 1 + 1 + 1)", t.coins_confirmed == 7 && t.coins_pending == 2 && t.checked == 46,
          "cc=%d cp=%d checked=%d", t.coins_confirmed, t.coins_pending, t.checked);
    CHECK("overall ok, price and fee from the mainnet server", s->status == ST_OK && s->tip == 976412 && s->price == 100000 && s->fee == 4,
          "status=%s tip=%d price=%.0f", sync_status_name(s->status), s->tip, s->price);
    CHECK("next pass in about 10 minutes", wait > 590000 && wait <= 600000, "wait=%u", wait);
    CHECK("deposit face uses the first source with an address", sync_deposit_source(&c, s) == 0, "di=%d", sync_deposit_source(&c, s));

    /* ---------- one source failing keeps its last good numbers ---------- */
    mock("/mock/fail?addr=%s&code=500", TR_ADDR);
    time_t good_before = R(2)->last_good;
    wait = sync_step(true);
    look();
    b = R(2);
    CHECK("failing source: marked stale with the server's error", b && b->status == SS_STALE && strstr(b->error, "HTTP 500") && b->why == WHY_SERVER, "status=%s err=%s", st(2), b ? b->error : "");
    CHECK("failing source: last numbers kept", b && b->have_data && b->confirmed == 300000 && b->last_good == good_before, "conf=%lld", b ? (long long)b->confirmed : 0);
    CHECK("failing source: still in the total", t.confirmed == 2219458 && t.counted == 4 && t.failing == 1, "conf=%lld failing=%d", (long long)t.confirmed, t.failing);
    CHECK("others fine", R(1)->status == SS_OK && R(3)->status == SS_OK && R(5)->status == SS_OK, "%s %s %s", st(1), st(3), st(5));
    CHECK("overall: partial, naming the source", s->status == ST_PARTIAL && !strncmp(s->error, "Taproot coins: ", 15), "status=%s err=%s", sync_status_name(s->status), s->error);
    CHECK("retry due in a minute", wait > 55000 && wait <= 60000, "wait=%u", wait);

    /* ---------- a minute later only the failed source is asked again ---------- */
    mock("/mock/reset");
    host_clock_skip_us += 61 * 1000000LL;
    sync_step(false);
    look();
    CHECK("retry: only the failed source asked", hits(TR_ADDR) == 1 && hits(NULL) == 1, "tr=%d all=%d", hits(TR_ADDR), hits(NULL));
    CHECK("retry: back to ok", R(2)->status == SS_OK && s->status == ST_OK, "status=%s", st(2));

    /* ---------- a new source that fails on its first check counts nothing ---------- */
    mock("/mock/fail?addr=%s&code=503", UNUSED);
    post("{\"source_add\":{\"label\":\"Gift\",\"text\":\"%s\"}}", UNUSED);   // id 6
    CHECK("adding a source asks the sync to look", ch.sync, "sync flag not set");
    mock("/mock/clearhits");
    sync_step(false);
    look();
    CHECK("new source: only it is checked", hits(UNUSED) == 1 && hits(NULL) == 1, "all=%d", hits(NULL));
    CHECK("new source failing first time: failed, nothing counted", R(6) && R(6)->status == SS_FAILED && !R(6)->have_data && strstr(R(6)->error, "HTTP 503") &&
          t.confirmed == 2219458 && t.failing == 1, "status=%s conf=%lld", st(6), (long long)t.confirmed);
    mock("/mock/reset");

    /* ---------- edits rescan only what they touch ---------- */
    post("{\"source_update\":{\"id\":1,\"label\":\"Renamed\"}}");
    sync_step(false);
    CHECK("rename: no lookups at all", hits(NULL) == 0, "lookups=%d", hits(NULL));
    post("{\"source_update\":{\"id\":5,\"text\":\"%s\"}}", UNUSED2);
    sync_step(false);
    look();
    CHECK("new text: only that source is checked", hits(UNUSED2) == 1 && hits(NULL) == 1, "all=%d", hits(NULL));
    CHECK("new text: its old numbers are gone", R(5) && R(5)->status == SS_OK && R(5)->confirmed == 0 && t.confirmed == 2219458 - 12345,
          "conf=%lld total=%lld", R(5) ? (long long)R(5)->confirmed : -1, (long long)t.confirmed);
    post("{\"source_remove\":2}");
    look();     // no sync pass in between
    CHECK("removed source leaves the total at once", t.confirmed == 2219458 - 12345 - 300000 && !R(2), "total=%lld", (long long)t.confirmed);
    post("{\"source_order\":[3,1,4,5,6]}");
    mock("/mock/reset");
    sync_step(false);
    look();
    CHECK("reorder: no lookups", hits(NULL) == 0, "lookups=%d", hits(NULL));
    CHECK("reorder: deposit face now uses the testnet address (first with one)", sync_deposit_source(&c, s) == 0 && !strcmp(sync_result(&c, s, 0)->next_addr, TESTNET),
          "di=%d", sync_deposit_source(&c, s));
    post("{\"source_order\":[1,3,4,5,6]}");
    post("{\"mempool\":{\"fiat\":\"EUR\"}}");
    mock("/mock/reset");
    sync_step(false);
    look();
    CHECK("fiat change: new price, no address lookups", hits(NULL) == 0 && s->price == 92000 && !strcmp(s->price_cur, "EUR"), "lookups=%d price=%.0f", hits(NULL), s->price);
    CHECK("  and the US dollar price from the same answer, one lookup", s->price_usd == 100000 && price_hits() == 1, "usd=%.0f lookups=%d", s->price_usd, price_hits());

    /* ---------- 0.4.0: the price display, with fiat off (the Balance and Price faces show it themselves) ---------- */
    post("{\"mempool\":{\"fiat\":\"off\"},\"display\":{\"face\":\"goal\"}}");
    mock("/mock/reset");
    sync_step(false);
    look();
    CHECK("fiat off, no price shown: the price is not asked for", price_hits() == 0 && s->price == 0 && s->price_usd == 0, "lookups=%d usd=%.0f", price_hits(), s->price_usd);
    post("{\"display\":{\"price_show\":\"price\"}}");
    CHECK("  turning the price on asks the sync to look", ch.sync, "sync flag not set");
    sync_step(false);
    look();
    CHECK("fiat off, price shown: the US dollar price is fetched (one lookup), no address lookups", price_hits() == 1 && s->price_usd == 100000 && s->price == 0 &&
          hits(NULL) == 0, "lookups=%d usd=%.0f addr=%d", price_hits(), s->price_usd, hits(NULL));
    post("{\"display\":{\"price_show\":\"off\"}}");
    mock("/mock/clearhits");
    sync_step(false);
    look();
    CHECK("fiat off, price turned off again: no lookup, and no stale price kept", ch.sync && price_hits() == 0 && s->price_usd == 0, "lookups=%d usd=%.0f", price_hits(), s->price_usd);
    post("{\"display\":{\"face\":\"price\"}}");
    CHECK("  choosing the Price face asks the sync to look", ch.sync, "sync flag not set");
    sync_step(false);
    look();
    CHECK("fiat off, Price face: the US dollar price is fetched", price_hits() == 1 && s->price_usd == 100000, "lookups=%d usd=%.0f", price_hits(), s->price_usd);
    post("{\"display\":{\"face\":\"goal\"}}");
    mock("/mock/clearhits");
    sync_step(false);
    look();
    CHECK("fiat off, back to the goal face: no lookup, no price kept", ch.sync && price_hits() == 0 && s->price_usd == 0, "lookups=%d usd=%.0f", price_hits(), s->price_usd);
    post("{\"display\":{\"face\":\"balance\"}}");
    CHECK("  choosing the Balance face asks the sync to look", ch.sync, "sync flag not set");
    sync_step(false);
    look();
    CHECK("fiat off, Balance face (0.4.1, it shows the price): the US dollar price is fetched", price_hits() == 1 && s->price_usd == 100000,
          "lookups=%d usd=%.0f", price_hits(), s->price_usd);
    // NZD: the server's US dollar price times an exchange rate; the US dollar price is kept even with no rate
    post("{\"mempool\":{\"fiat\":\"NZD\",\"fx_url\":\"%s/no-rates-here\"}}", MOCK);
    mock("/mock/clearhits");
    sync_step(false);
    look();
    CHECK("NZD without a rate: no NZD price, but the US dollar price (one lookup)", s->price == 0 && s->price_usd == 100000 && price_hits() == 1,
          "price=%.0f usd=%.0f lookups=%d", s->price, s->price_usd, price_hits());
    post("{\"mempool\":{\"fiat\":\"EUR\"}}");
    sync_step(false);
    look();

    /* ---------- the server goes away ---------- */
    int64_t total_before = t.confirmed;
    post("{\"mempool\":{\"url\":\"http://127.0.0.1:9\"}}");
    double t0 = now_s();
    sync_step(false);
    double took = now_s() - t0;
    look();
    CHECK("server down: every source kept, marked stale", R(1)->status == SS_STALE && R(3)->status == SS_STALE && R(5)->status == SS_STALE &&
          t.confirmed == total_before, "%s %s %s total=%lld", st(1), st(3), st(5), (long long)t.confirmed);
    CHECK("server down: overall offline with the reason", s->status == ST_OFFLINE && strstr(s->error, "Could not connect"), "status=%s err=%s", sync_status_name(s->status), s->error);
    CHECK("server down: mainnet sources share one failed attempt", !strcmp(R(1)->error, R(5)->error), "%s / %s", R(1)->error, R(5)->error);
    printf("  (pass with the server down took %.2f s)\n", took);
    post("{\"mempool\":{\"url\":\"%s\"}}", MOCK);
    sync_step(false);
    look();
    CHECK("server back: all ok again", s->status == ST_OK && R(1)->status == SS_OK && R(3)->status == SS_OK && R(6)->status == SS_OK,
          "status=%s %s %s %s", sync_status_name(s->status), st(1), st(3), st(6));
    post("{\"source_remove\":6}");

    /* ---------- the Mempool tab set to one network ---------- */
    post("{\"mempool\":{\"network\":\"mainnet\"}}");
    sync_step(false);
    look();
    CHECK("network set to mainnet: the testnet source says why it is not checked", R(3)->status == SS_STALE && strstr(R(3)->error, "testnet wallet, but the Mempool tab is set to Mainnet"),
          "status=%s err=%s", st(3), R(3)->error);
    CHECK("  mainnet sources fine", R(1)->status == SS_OK && R(5)->status == SS_OK, "%s %s", st(1), st(5));
    post("{\"mempool\":{\"network\":\"auto\"}}");
    sync_step(false);

    /* ---------- a change during a long scan ---------- */
    mock("/mock/reset");
    mock("/mock/delay?ms=30");
    pthread_t th;
    pthread_create(&th, NULL, step_thread, (void *)1);
    usleep(400000);
    post("{\"source_add\":{\"label\":\"Late\",\"text\":\"%s\"}}", TR_ADDR);       // id 7, another source: does not stop the scan
    int late = ch.added_id;
    pthread_join(th, NULL);
    look();
    CHECK("adding a source during a scan lets it finish", g_wait > 0 && R(1)->status == SS_OK && hits("bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu") == 1,
          "wait=%u status=%s", g_wait, st(1));
    mock("/mock/reset");
    sync_step(false);
    look();
    CHECK("  and the new source is checked next, alone", R(late) && R(late)->status == SS_OK && hits(TR_ADDR) == 1 && hits(NULL) == 1, "status=%s all=%d", st(late), hits(NULL));
    mock("/mock/delay?ms=30");
    pthread_create(&th, NULL, step_thread, (void *)1);
    usleep(400000);
    post("{\"wallet\":{\"gap_limit\":21}}");                                         // changes what the scan is doing
    pthread_join(th, NULL);
    look();
    CHECK("changing the gap limit during a scan stops it", g_wait == 0 && R(1)->status == SS_OK && R(1)->have_data && R(1)->checked == 43,
          "wait=%u status=%s checked=%d", g_wait, st(1), R(1)->checked);
    mock("/mock/delay?ms=0");
    sync_step(false);
    look();
    CHECK("  then scans again with the new limit", R(1)->status == SS_OK && R(1)->checked == 45, "checked=%d", R(1)->checked);

    /* ---------- six sources ---------- */
    post("{\"source_add\":{\"text\":\"%s\"}}", "37VucYSaXLCAsxYyAPfbSi9eh4iEcbShgf");
    look();
    CHECK("six sources configured", c.nsources == 6, "n=%d", c.nsources);
    sync_step(true);
    look();
    int okc = 0;
    for (int i = 0; i < c.nsources; i++) { const src_state_t *r = sync_result(&c, s, i); okc += r && (r->status == SS_OK || r->status == SS_UNSUPPORTED); }
    CHECK("six sources: all checked", okc == 6 && s->status == ST_OK, "ok=%d status=%s", okc, sync_status_name(s->status));

    /* ---------- Wi-Fi gone ---------- */
    host_net_connected = false;
    wait = sync_step(true);
    look();
    CHECK("no Wi-Fi: offline, numbers kept, look again in 5 s", s->status == ST_OFFLINE && strstr(s->error, "Wi-Fi") && wait == 5000 && t.counted == 5,
          "status=%s wait=%u counted=%d", sync_status_name(s->status), wait, t.counted);
    host_net_connected = true;

    /* ---------- demo mode and back ---------- */
    sync_demo(true);
    look();
    CHECK("demo: sample numbers for each configured source", s->demo && t.counted == 6 && t.confirmed == 2797113 + 1250000 + 480000 + 125000 + 64000 + 21000, "counted=%d", t.counted);
    sync_demo(false);
    sync_step(false);
    look();
    CHECK("demo off: real numbers back", !s->demo && s->status == ST_OK && R(1)->confirmed == 1837113, "status=%s", sync_status_name(s->status));

    free(s);
    return SUMMARY("sync");
}
