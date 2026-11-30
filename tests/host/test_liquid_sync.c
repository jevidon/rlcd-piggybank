// A Liquid source next to Bitcoin sources, end to end: the firmware's sync.c, lsync.c, elements.c and liquid.c
// against mock_elements.py (real transactions blinded to a public test wallet, from make_liquid_fixture) and
// mock_mempool.py. Exact totals, the outpoint cache, the scan window, spent and new coins, and each failure the
// node can cause, with the Bitcoin sources left alone.
// Usage: test_liquid_sync MEMPOOL_URL ELEMENTS_URL FIXTURE.json
#include "check.h"
#include "config.h"
#include "sync.h"
#include "lsync.h"
#include "liquid.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "util.h"
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/time.h>
#include <curl/curl.h>

extern int host_verbose;
#define BIP84 "wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyh"
#define P2PKH "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA"
#define MASTER "b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04"
#define BTC_TOTAL (1837113 + 12345)

static const char *MEMPOOL, *ELEMENTS;
static char wallet[700];
static config_t c;
static app_state_t *s;
static sync_totals_t t;
static config_change_t ch;
static char err[220];

static size_t sink(char *p, size_t a, size_t b, void *ud)
{
    char *buf = ud;
    size_t have = strlen(buf), n = a * b;
    if (have + n < 65535) { memcpy(buf + have, p, n); buf[have + n] = 0; }
    return n;
}
static char *get(const char *base, const char *fmt, ...)
{
    static char body[65536];
    char path[512], url[700];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(path, sizeof path, fmt, ap);
    va_end(ap);
    snprintf(url, sizeof url, "%s%s", base, path);
    body[0] = 0;
    CURL *h = curl_easy_init();
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, sink);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, body);
    curl_easy_perform(h);
    curl_easy_cleanup(h);
    return body;
}
static int calls(const char *method)
{
    cJSON *j = cJSON_Parse(get(ELEMENTS, "/mock/calls"));
    const cJSON *v = cJSON_GetObjectItem(cJSON_GetObjectItem(j, "calls"), method);
    int n = cJSON_IsNumber(v) ? v->valueint : 0;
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
static void look(void) { config_snapshot(&c); sync_get(s); sync_totals(&c, s, &t); }
static const src_state_t *R(int id)
{
    for (int i = 0; i < c.nsources; i++) if (c.sources[i].id == id) return sync_result(&c, s, i);
    return NULL;
}
static const char *st(int id) { const src_state_t *r = R(id); return r ? sync_source_status_name(r->status) : "none"; }
static double now_s(void) { struct timeval tv; gettimeofday(&tv, NULL); return tv.tv_sec + tv.tv_usec / 1e6; }

// Runs sync passes until the Liquid source has a settled result (not checking, no scan running).
static double settle(int id, double max_s)
{
    double t0 = now_s();
    for (;;) {
        sync_step(false);
        look();
        const src_state_t *r = R(id);
        if (r && r->status != SS_SYNCING && r->status != SS_WAITING && !lsync_busy()) break;
        if (now_s() - t0 > max_s) { printf("  (gave up waiting after %.0f s, status %s)\n", max_s, st(id)); break; }
        usleep(50000);
    }
    return now_s() - t0;
}
static bool btc_fine(void) { return R(1) && R(1)->status == SS_OK && R(2) && R(2)->status == SS_OK; }

static int cache_entries(void)
{
    nvs_handle_t h;
    size_t len = 0;
    nvs_open("pb", NVS_READONLY, &h);
    if (nvs_get_blob(h, "lqcache", NULL, &len) != ESP_OK) return -1;
    return (int)((len - 4) / 59);
}
static int window_end0(void)
{
    nvs_handle_t h;
    int32_t w[5 * 12];
    size_t len = sizeof w;
    nvs_open("pb", NVS_READONLY, &h);
    if (nvs_get_blob(h, "lqwin", w, &len) != ESP_OK) return -1;
    return w[1];
}

int main(int argc, char **argv)
{
    MEMPOOL = argv[1];
    ELEMENTS = argv[2];
    host_verbose = getenv("VERBOSE") != NULL;
    FILE *ff = fopen(argv[3], "rb");
    static char fx[400000];
    fx[fread(fx, 1, sizeof fx - 1, ff)] = 0;
    fclose(ff);
    cJSON *fj = cJSON_Parse(fx);
    snprintf(wallet, sizeof wallet, "%s", cJSON_GetObjectItem(fj, "descriptor")->valuestring);
    s = calloc(1, sizeof *s);
    nvs_flash_erase();
    btc_init();
    liquid_init();
    config_init();
    lsync_init();
    sync_init();
    get(MEMPOOL, "/mock/reset");
    get(ELEMENTS, "/mock/reset");

    post("{\"mempool\":{\"url\":\"%s\"},\"liquid\":{\"url\":\"%s\",\"rpc_user\":\"piggy\",\"rpc_pass\":\"liquid-secret\"}}", MEMPOOL, ELEMENTS);
    post("{\"source_add\":{\"label\":\"Savings\",\"text\":\"%s\"}}", BIP84);       // id 1
    post("{\"source_add\":{\"label\":\"Old address\",\"text\":\"%s\"}}", P2PKH);   // id 2
    post("{\"source_add\":{\"label\":\"Liquid\",\"text\":\"%s\"}}", wallet);       // id 3
    int L = 3;

    /* ---------- the first sync: exact numbers, and the window widened for a coin near its end ---------- */
    sync_step(true);
    look();
    // (the Liquid scan runs alongside; against the local stand-in it may already be done: the slow-node check below shows it does not wait)
    CHECK("Bitcoin sources done in the first pass", btc_fine() && (R(L)->status == SS_SYNCING || R(L)->status == SS_OK),
          "%s %s %s", st(1), st(2), st(L));
    double took = settle(L, 30);
    const src_state_t *q = R(L);
    CHECK("Liquid: ok", q && q->status == SS_OK, "status=%s err=%s", st(L), q ? q->error : "");
    CHECK("Liquid: 2,778,000 L-BTC sats (150,000 + 2,500,000 + 77,000 + 40,000 explicit + 5,000 + 6,000)", q && q->confirmed == 2778000 && q->pending == 0,
          "confirmed=%lld", q ? (long long)q->confirmed : -1);
    CHECK("Liquid: 6 L-BTC coins, 1 in another asset left out, none unreadable", q && q->coins_confirmed == 6 && q->lq_other == 1 && q->lq_unreadable == 0 && q->ncoins == 6,
          "coins=%d other=%d unreadable=%d", q ? q->coins_confirmed : -1, q ? q->lq_other : -1, q ? q->lq_unreadable : -1);
    CHECK("Liquid: receive window widened to 1,850 for the coin at 850, so the coin at 1,500 was found", q && q->lq_end[0] == 1850 && q->lq_end[1] == 999,
          "end=%d,%d", q ? q->lq_end[0] : -1, q ? q->lq_end[1] : -1);
    CHECK("Liquid: deposit address is the confidential receive #1501", q && q->next_idx == 1501 && !strncmp(q->next_addr, "lq1", 3), "idx=%d addr=%.12s", q ? q->next_idx : -1, q ? q->next_addr : "");
    CHECK("totals: Bitcoin and Liquid added up, 4,627,458 confirmed + 50,000 unconfirmed", t.confirmed == BTC_TOTAL + 2778000 && t.pending == 50000 && t.counted == 3,
          "confirmed=%lld pending=%lld counted=%d", (long long)t.confirmed, (long long)t.pending, t.counted);
    // 6 confidential outputs in 5 transactions (the USDt output shares receive #3's transaction, which is read once)
    CHECK("node calls: 2 scans (the second after widening), 5 transactions fetched, explicit coin not fetched", calls("scantxoutset") == 2 && calls("getrawtransaction") == 5,
          "scans=%d txs=%d", calls("scantxoutset"), calls("getrawtransaction"));
    cJSON *cj = cJSON_Parse(get(ELEMENTS, "/mock/calls"));
    const cJSON *viol = cJSON_GetObjectItem(cj, "violations"), *scans = cJSON_GetObjectItem(cj, "scans");
    char *sc = cJSON_PrintUnformatted(scans);
    CHECK("scan objects: plain wpkh(...)/0/* and /1/*, no ct(), slip77, blinding key, <0;1> or checksum", cJSON_GetArraySize(viol) == 0 &&
          strstr(sc, "wpkh([00000000/84h/1776h/0h]xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/0/*) [0, 999]") &&
          strstr(sc, "/1/*) [0, 999]") && strstr(sc, "/0/*) [0, 1850]"), "violations=%s scans=%s", cJSON_PrintUnformatted(viol), sc);
    printf("  scan objects sent: %s\n  (first sync of the Liquid source took %.2f s)\n", sc, took);
    free(sc);
    cJSON_Delete(cj);
    CHECK("cache and window kept in flash: 7 coins, receive window 1,850", cache_entries() == 7 && window_end0() == 1850, "entries=%d end=%d", cache_entries(), window_end0());

    /* ---------- a second sync reads no transactions ---------- */
    get(ELEMENTS, "/mock/clearcalls");
    sync_step(true);
    settle(L, 30);
    CHECK("second sync: one scan, zero getrawtransaction (all from the cache), same total", calls("scantxoutset") == 1 && calls("getrawtransaction") == 0 &&
          R(L)->confirmed == 2778000 && R(L)->status == SS_OK, "scans=%d txs=%d confirmed=%lld", calls("scantxoutset"), calls("getrawtransaction"), (long long)R(L)->confirmed);

    /* ---------- a spent coin leaves, a new one arrives ---------- */
    get(ELEMENTS, "/mock/spend?name=receive5");
    get(ELEMENTS, "/mock/set?include=later");
    get(ELEMENTS, "/mock/clearcalls");
    sync_step(true);
    settle(L, 30);
    CHECK("spent coin left the total, new coin counted: 2,778,000 - 77,000 + 12,000", R(L)->confirmed == 2713000 && calls("getrawtransaction") == 1,
          "confirmed=%lld txs=%d", (long long)R(L)->confirmed, calls("getrawtransaction"));
    CHECK("cache follows: the spent coin is forgotten", cache_entries() == 7, "entries=%d", cache_entries());

    /* ---------- a slow node does not hold up the Bitcoin sources ---------- */
    get(ELEMENTS, "/mock/set?include=later&delay=2500");
    double t0 = now_s();
    sync_step(true);
    double pass = now_s() - t0;
    look();
    CHECK("slow Liquid scan: the Bitcoin pass returns without waiting for it", pass < 2.0 && btc_fine() && R(L)->status == SS_SYNCING, "pass took %.2f s, %s", pass, st(L));
    printf("  (Bitcoin pass %.2f s while the Liquid scan was held 2.5 s by the node)\n", pass);
    settle(L, 30);
    CHECK("  and the Liquid result arrives afterwards", R(L)->status == SS_OK && R(L)->confirmed == 2713000, "status=%s", st(L));
    get(ELEMENTS, "/mock/set?include=later&delay=0");

    /* ---------- the node's failures: each named, the last numbers kept, the others untouched ---------- */
    post("{\"liquid\":{\"rpc_pass\":\"wrong\"}}");
    CHECK("changing the node settings asks for a new scan", ch.sync, "sync flag not set");
    settle(L, 30);
    CHECK("wrong RPC password: says so, keeps the last amount", R(L)->status == SS_STALE && strstr(R(L)->error, "HTTP 401") && R(L)->why == WHY_LQ_LOGIN && R(L)->confirmed == 2713000 && btc_fine(),
          "status=%s err=%s", st(L), R(L)->error);
    CHECK("  overall: partial, the Bitcoin total unaffected", s->status == ST_PARTIAL && t.confirmed == BTC_TOTAL + 2713000, "status=%s", sync_status_name(s->status));
    post("{\"liquid\":{\"rpc_pass\":\"liquid-secret\"}}");
    settle(L, 30);
    CHECK("right password again: ok", R(L)->status == SS_OK && s->status == ST_OK, "status=%s %s", st(L), R(L)->error);

    get(ELEMENTS, "/mock/set?include=later&ibd=1");
    sync_step(true);
    settle(L, 30);
    CHECK("node still syncing: says so, with verificationprogress, never blocks of headers", R(L)->status == SS_STALE && R(L)->why == WHY_LQ_SYNCING &&
          strstr(R(L)->error, "still catching up with the chain (6.8% done, at block 280,781)") && !strstr(R(L)->error, "321") &&
          R(L)->sync_permille == 68 && R(L)->sync_block == 280781 && btc_fine(), "status=%s why=%s err=%s", st(L), sync_why_name(R(L)->why), R(L)->error);
    CHECK("  a wait, not a fault: overall waiting, not offline or partial", s->status == ST_WAITING && !strcmp(sync_status_name(s->status), "waiting") &&
          strstr(s->error, "still catching up"), "status=%s err=%s", sync_status_name(s->status), s->error);
    get(ELEMENTS, "/mock/set?include=later&ibd=1&vp=-1");
    sync_step(true);
    settle(L, 30);
    CHECK("node syncing without verificationprogress: the block alone", strstr(R(L)->error, "(at block 280,781)") && R(L)->sync_permille == -1 && s->status == ST_WAITING,
          "err=%s", R(L)->error);
    get(ELEMENTS, "/mock/set?include=later&chain=liquidtestnet");
    sync_step(true);
    settle(L, 30);
    CHECK("node on another chain: named, a fault", R(L)->status == SS_STALE && R(L)->why == WHY_LQ_CHAIN && strstr(R(L)->error, "is on liquidtestnet") && s->status == ST_PARTIAL,
          "why=%s err=%s status=%s", sync_why_name(R(L)->why), R(L)->error, sync_status_name(s->status));
    get(ELEMENTS, "/mock/set?include=later&chain=liquidv1&ibd=0&vp=-2");

    get(ELEMENTS, "/mock/set?include=later,pruned&ibd=0&pruned=1");
    sync_step(true);
    settle(L, 30);
    CHECK("pruned node: incomplete, explains an unpruned node is needed", R(L)->status == SS_INCOMPLETE && strstr(R(L)->error, "pruned") && strstr(R(L)->error, "prune=0") && R(L)->why == WHY_LQ_PRUNED &&
          R(L)->confirmed == 2713000 && btc_fine(), "status=%s err=%s confirmed=%lld", st(L), R(L)->error, (long long)R(L)->confirmed);
    CHECK("  overall: partial, the incomplete wallet named", s->status == ST_PARTIAL && !strncmp(s->error, "Liquid:", 7), "status=%s err=%s", sync_status_name(s->status), s->error);

    get(ELEMENTS, "/mock/set?include=later,big&pruned=0");
    sync_step(true);
    settle(L, 30);
    CHECK("oversized transaction: incomplete, not read", R(L)->status == SS_INCOMPLETE && strstr(R(L)->error, "over 500 KB") && R(L)->confirmed == 2713000 && btc_fine(),
          "status=%s err=%s", st(L), R(L)->error);

    get(ELEMENTS, "/mock/set?include=later,corrupt");
    get(ELEMENTS, "/mock/clearcalls");
    sync_step(true);
    settle(L, 30);
    CHECK("corrupted range proof: incomplete, the coin not counted", R(L)->status == SS_INCOMPLETE && strstr(R(L)->error, "could not be unblinded") &&
          R(L)->confirmed == 2713000 && R(L)->lq_unreadable == 1 && btc_fine(), "status=%s err=%s", st(L), R(L)->error);
    get(ELEMENTS, "/mock/clearcalls");
    sync_step(true);
    settle(L, 30);
    CHECK("  next sync: the bad coin is remembered, not fetched again, still incomplete", calls("getrawtransaction") == 0 && R(L)->status == SS_INCOMPLETE,
          "txs=%d status=%s", calls("getrawtransaction"), st(L));

    get(ELEMENTS, "/mock/set?include=later&busy=1&busy_polls=2");
    get(ELEMENTS, "/mock/clearcalls");
    sync_step(true);
    settle(L, 30);
    CHECK("another scan running on the node: waits for it (polls status), then scans", R(L)->status == SS_OK && calls("scantxoutset") >= 4 && R(L)->confirmed == 2713000,
          "status=%s scantxoutset calls=%d err=%s", st(L), calls("scantxoutset"), R(L)->error);
    get(ELEMENTS, "/mock/set?include=later&busy=100&busy_polls=1000");
    sync_step(true);
    settle(L, 30);
    CHECK("node busy the whole time: gives up for now and says so, keeps the amount", R(L)->status == SS_STALE && strstr(R(L)->error, "busy with another scan") &&
          R(L)->confirmed == 2713000 && btc_fine(), "status=%s err=%s", st(L), R(L)->error);

    /* ---------- the other field names the node might use ---------- */
    get(ELEMENTS, "/mock/set?include=later&busy=0&naming=alt");
    char nosum[700];
    snprintf(nosum, sizeof nosum, "%s", wallet);
    *strrchr(nosum, '#') = 0;                         // same wallet, other text: a new source key, nothing cached
    post("{\"source_update\":{\"id\":%d,\"text\":\"%s\"}}", L, nosum);
    get(ELEMENTS, "/mock/clearcalls");
    settle(L, 30);
    CHECK("valuecommitment / value names read the same: 2,713,000 again from scratch", R(L)->status == SS_OK && R(L)->confirmed == 2713000 && calls("getrawtransaction") == 5,
          "status=%s confirmed=%lld txs=%d err=%s", st(L), (long long)R(L)->confirmed, calls("getrawtransaction"), R(L)->error);

    /* ---------- a Liquid wallet alone, with no balance yet: what is holding it up ---------- */
    post("{\"source_remove\":1}");
    post("{\"source_remove\":2}");
    post("{\"source_update\":{\"id\":%d,\"text\":\"%s\"}}", L, wallet);        // back to the text with its checksum: a fresh result
    get(ELEMENTS, "/mock/set?include=later&ibd=1");
    sync_step(false);
    settle(L, 30);
    CHECK("Liquid only, node syncing, no balance yet: waiting (not offline)", s->status == ST_WAITING && !s->have_data && R(L)->status == SS_FAILED && R(L)->why == WHY_LQ_SYNCING,
          "status=%s have=%d src=%s why=%s", sync_status_name(s->status), s->have_data, st(L), sync_why_name(R(L)->why));
    post("{\"liquid\":{\"url\":\"http://127.0.0.1:9\"}}");
    settle(L, 30);
    CHECK("Liquid only, node unreachable: offline, the Liquid node named", s->status == ST_OFFLINE && R(L)->why == WHY_LQ_UNREACHABLE && strstr(s->error, "Liquid node"),
          "status=%s why=%s err=%s", sync_status_name(s->status), sync_why_name(R(L)->why), s->error);
    post("{\"liquid\":{\"url\":\"%s\",\"rpc_pass\":\"nope\"}}", ELEMENTS);
    settle(L, 30);
    CHECK("Liquid only, login refused: offline, why login", s->status == ST_OFFLINE && R(L)->why == WHY_LQ_LOGIN, "status=%s why=%s", sync_status_name(s->status), sync_why_name(R(L)->why));
    post("{\"liquid\":{\"url\":\"\"}}");
    sync_step(false);
    look();
    CHECK("Liquid only, no node set: no countable wallet, the reason is the missing node", s->status == ST_NOWALLET && !s->wallet_ok && R(L)->why == WHY_LQ_NOT_SET &&
          strstr(s->error, "Add your Liquid node"), "status=%s why=%s err=%s", sync_status_name(s->status), sync_why_name(R(L)->why), s->error);

    /* ---------- nothing secret in the log ---------- */
    char line[128];
    int leaks = 0, rpc_lines = 0;
    for (int i = 0; pb_log_get(i, line, sizeof line); i++) {
        if (strstr(line, "liquid-secret") || strstr(line, MASTER) || strstr(line, "xpub") || strstr(line, "Basic ")) { leaks++; printf("  leak: %s\n", line); }
        if (strstr(line, "liquid rpc:")) rpc_lines++;
    }
    CHECK("log: each RPC call logged (method, HTTP status, size, time), no password, key or descriptor", leaks == 0 && rpc_lines > 0, "leaks=%d rpc lines=%d", leaks, rpc_lines);
    for (int i = 0; pb_log_get(i, line, sizeof line); i++) if (strstr(line, "liquid")) { printf("  log: %s\n", line); if (i > 60) break; }

    free(s);
    return SUMMARY("liquid sync");
}
