// Liquid sources: scantxoutset on the owner's Elements node, then each new coin's raw transaction,
// unblinded on the device with the wallet's SLIP-77 key. See lsync.h and docs/liquid-elements-rpc.md.
#include "lsync.h"
#include "elements.h"
#include "liquid.h"
#include "source.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "nvs.h"

#ifndef LSYNC_BUSY_POLL_MS
#define LSYNC_BUSY_POLL_MS 10000      // while another scan runs on the node, ask every 10 s ...
#endif
#ifndef LSYNC_BUSY_WAIT_MS
#define LSYNC_BUSY_WAIT_MS (5 * 60 * 1000)   // ... for up to 5 minutes
#endif
#define SCAN_STACK 16384             // HTTP (and TLS for an https:// node), descriptor parsing, NVS writes

/* ---------- the outpoint cache ---------- */
enum { CK_LBTC = 1, CK_OTHER = 2, CK_UNREADABLE = 3 };
typedef struct __attribute__((packed)) {
    uint32_t key;                     // source_key() of the wallet
    uint8_t txid[32];                 // display byte order
    uint32_t vout;
    uint64_t value;                   // sats, for CK_LBTC
    uint32_t index;
    uint8_t chain;                    // 0, 1, or 255 when not known
    uint8_t kind;
    uint8_t seen;                     // returned by the scan in progress (stored, but reset at load)
    int32_t height;
} centry_t;                           // 59 bytes; LSYNC_CACHE_NVS of them is about 7.5 KB in flash

typedef struct {
    uint32_t key;
    int32_t end[2];
    int32_t high[2];
} win_t;

typedef struct {
    int id;
    uint32_t key;
    uint32_t gen;
    char text[SOURCE_TEXT_MAX + 1];
    char url[160], user[64], pass[128];
    bool scan_change;
} job_t;

// One unblinding, handed to the PSRAM-stack worker.
typedef struct {
    const uint8_t *tx;
    size_t len;
    uint32_t vout;
    uint8_t txid[32];
    uint8_t script[40];
    size_t script_len;
    uint8_t master[32];
    liquid_err_t rc;
    int mismatch;                     // 1: a different transaction, 2: a different script
    liquid_unblinded_t u;
    int ms;
    unsigned stack_unused;
} ub_job_t;

static SemaphoreHandle_t s_mtx;
static QueueHandle_t s_jobq, s_ubq, s_ubdone;
static job_t *s_job;
static lsync_result_t *s_result;
static bool s_have_result;
static volatile bool s_busy;
static volatile uint32_t s_gen;
static void (*s_done)(void);
static centry_t *s_cache;
static int s_ncache;
static win_t s_win[MAX_SOURCES * 2];
static int s_nwin;

static void wipe(void *p, size_t n) { volatile uint8_t *v = p; while (n--) *v++ = 0; }

/* ---------- flash: only the scan task (internal stack) and lsync_init write or read it ---------- */
static void load_state(void)
{
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = 0;
    if (nvs_get_blob(h, "lqcache", NULL, &len) == ESP_OK && len >= 4 && (len - 4) % sizeof(centry_t) == 0) {
        uint8_t *b = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (b && nvs_get_blob(h, "lqcache", b, &len) == ESP_OK && !memcmp(b, "LQC1", 4)) {
            int n = (int)((len - 4) / sizeof(centry_t));
            if (n > LSYNC_CACHE_NVS) n = LSYNC_CACHE_NVS;
            memcpy(s_cache, b + 4, n * sizeof(centry_t));
            s_ncache = n;
            for (int i = 0; i < n; i++) s_cache[i].seen = 0;
        }
        free(b);
    }
    len = sizeof s_win;
    if (nvs_get_blob(h, "lqwin", s_win, &len) == ESP_OK && len % sizeof(win_t) == 0) s_nwin = (int)(len / sizeof(win_t));
    nvs_close(h);
    pb_log("liquid: %d remembered coins, %d scan windows", s_ncache, s_nwin);
}

static void save_cache(void)
{
    int n = s_ncache < LSYNC_CACHE_NVS ? s_ncache : LSYNC_CACHE_NVS;
    size_t len = 4 + n * sizeof(centry_t);
    uint8_t *b = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b) return;
    memcpy(b, "LQC1", 4);
    memcpy(b + 4, s_cache, n * sizeof(centry_t));
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, "lqcache", b, len) == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
    free(b);
}

static void save_windows(void)
{
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "lqwin", s_win, s_nwin * sizeof(win_t)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static win_t *window_for(uint32_t key, bool make)
{
    for (int i = 0; i < s_nwin; i++) if (s_win[i].key == key) return &s_win[i];
    if (!make) return NULL;
    if (s_nwin == (int)(sizeof s_win / sizeof s_win[0])) {       // full: forget the oldest
        memmove(s_win, s_win + 1, sizeof s_win[0] * (s_nwin - 1));
        s_nwin--;
    }
    win_t *w = &s_win[s_nwin++];
    w->key = key;
    w->end[0] = w->end[1] = LSYNC_WINDOW;
    w->high[0] = w->high[1] = -1;
    return w;
}

void lsync_window(uint32_t key, int end[2], int high[2])
{
    end[0] = end[1] = LSYNC_WINDOW;
    high[0] = high[1] = -1;
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    win_t *w = window_for(key, false);
    if (w) { end[0] = w->end[0]; end[1] = w->end[1]; high[0] = w->high[0]; high[1] = w->high[1]; }
    xSemaphoreGive(s_mtx);
}

static centry_t *cache_find(uint32_t key, const uint8_t txid[32], uint32_t vout)
{
    for (int i = 0; i < s_ncache; i++)
        if (s_cache[i].key == key && s_cache[i].vout == vout && !memcmp(s_cache[i].txid, txid, 32)) return &s_cache[i];
    return NULL;
}

static centry_t *cache_add(uint32_t key)
{
    if (s_ncache == LSYNC_CACHE_RAM) {
        // full: drop an entry the scan in progress has not returned, another wallet's first
        int victim = -1;
        for (int i = 0; i < s_ncache && victim < 0; i++) if (s_cache[i].key != key) victim = i;
        for (int i = 0; i < s_ncache && victim < 0; i++) if (!s_cache[i].seen) victim = i;
        if (victim < 0) return NULL;
        s_cache[victim] = s_cache[--s_ncache];
    }
    centry_t *e = &s_cache[s_ncache++];
    memset(e, 0, sizeof *e);
    e->key = key;
    return e;
}

/* ---------- the unblind worker: PSRAM stack, no flash, no network ---------- */
static void do_unblind(ub_job_t *j)
{
    int64_t t0 = esp_timer_get_time();
    liquid_tx_info_t info;
    liquid_txout_t out;
    memset(&j->u, 0, sizeof j->u);
    j->mismatch = 0;
    j->rc = liquid_tx_output(j->tx, j->len, j->vout, &info, &out);
    if (j->rc == LIQUID_OK) {
        // the node must have sent the transaction asked for, with this wallet's script at that output
        if (memcmp(info.txid, j->txid, 32) != 0) j->mismatch = 1;
        else if (out.script_len != j->script_len || memcmp(out.script, j->script, j->script_len) != 0) j->mismatch = 2;
        else {
            uint8_t priv[32];
            if (!liquid_blinding_key(j->master, out.script, out.script_len, priv, NULL)) j->rc = LIQUID_ERR_ARG;
            else j->rc = liquid_unblind_txout(&out, priv, &j->u);
            wipe(priv, sizeof priv);
        }
    }
    j->ms = (int)((esp_timer_get_time() - t0) / 1000);
    j->stack_unused = (unsigned)uxTaskGetStackHighWaterMark(NULL);
}

static void unblind_task(void *arg)
{
    (void)arg;
    for (;;) {
        ub_job_t *j;
        if (xQueueReceive(s_ubq, &j, portMAX_DELAY) != pdTRUE) continue;
        do_unblind(j);
        xQueueSend(s_ubdone, &j, portMAX_DELAY);
    }
}

/* ---------- reading the node's answers ---------- */
typedef struct {
    uint8_t txid[32];
    uint32_t vout;
    uint8_t script[40];
    size_t script_len;
    int chain;                        // from the "desc" the node prints; -1 when not readable
    uint32_t index;
    int height;
    bool expl_value, expl_asset;
    int64_t value;
    uint8_t asset[32];                // display order
} unspent_t;

static bool hex32(const cJSON *v, uint8_t out[32])
{
    return cJSON_IsString(v) && strlen(v->valuestring) == 64 && liquid_hex_decode(v->valuestring, 64, out, 32) == 32;
}

// "wpkh([00000000/84'/1776'/0'/0/7]03...)#..." -> chain 0, index 7 (the last two steps of the key origin).
static void read_path(const char *desc, int *chain, uint32_t *index)
{
    *chain = -1;
    *index = 0;
    const char *end = desc ? strchr(desc, ']') : NULL;
    if (!end) return;
    const char *b = end;
    while (b > desc && b[-1] != '[') b--;
    uint32_t v[16];
    int n = 0;
    for (const char *p = b; p < end && n < 16;) {
        const char *q = p;
        while (q < end && *q != '/') q++;
        bool hard = q > p && (q[-1] == '\'' || q[-1] == 'h' || q[-1] == 'H');
        if (p != b) {                     // skip the fingerprint
            char num[12];
            size_t l = (size_t)(q - p) - (hard ? 1 : 0);
            if (!l || l >= sizeof num) return;
            memcpy(num, p, l);
            num[l] = 0;
            v[n++] = hard ? 0x80000000u : (uint32_t)strtoul(num, NULL, 10);
        }
        p = q + (q < end);
    }
    if (n >= 2 && v[n - 2] <= 1 && !(v[n - 1] & 0x80000000u)) { *chain = (int)v[n - 2]; *index = v[n - 1]; }
}

static bool read_unspent(const cJSON *o, unspent_t *u)
{
    memset(u, 0, sizeof *u);
    const cJSON *spk = cJSON_GetObjectItemCaseSensitive(o, "scriptPubKey");
    const cJSON *vout = cJSON_GetObjectItemCaseSensitive(o, "vout");
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(o, "height");
    if (!hex32(cJSON_GetObjectItemCaseSensitive(o, "txid"), u->txid) || !cJSON_IsNumber(vout) || !cJSON_IsString(spk)) return false;
    u->vout = (uint32_t)vout->valuedouble;
    u->script_len = liquid_hex_decode(spk->valuestring, strlen(spk->valuestring), u->script, sizeof u->script);
    if (!u->script_len) return false;
    u->height = cJSON_IsNumber(h) ? h->valueint : 0;
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(o, "desc");
    read_path(cJSON_IsString(d) ? d->valuestring : NULL, &u->chain, &u->index);
    // explicit fields when the output is not blinded; either name the node may use
    const cJSON *amt = cJSON_GetObjectItemCaseSensitive(o, "amount");
    if (!amt) amt = cJSON_GetObjectItemCaseSensitive(o, "value");
    if (amt && er_sats(amt, &u->value)) u->expl_value = true;
    const cJSON *as = cJSON_GetObjectItemCaseSensitive(o, "asset");
    if (as && hex32(as, u->asset)) u->expl_asset = true;
    return true;
}

// The plain Bitcoin-style key expression the node understands: "[fp/84h/1776h/0h]xpub..." without the
// path after the key, with a SLIP-132 ypub/zpub turned into xpub. From the ct(...) text.
static bool scan_base(const char *text, char *out, size_t outlen)
{
    char t[SOURCE_TEXT_MAX + 1];
    size_t n = 0;
    for (const char *p = text; *p && n + 1 < sizeof t; p++) if (*p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') t[n++] = *p;
    t[n] = 0;
    char *hash = strrchr(t, '#');
    if (hash) *hash = 0;
    char *w = strstr(t, "),");                         // after slip77(...)
    if (!w) return false;
    w += 2;
    static const char *pre[] = { "elsh(wpkh(", "sh(wpkh(", "elwpkh(", "wpkh(" };
    size_t pl = 0;
    for (int i = 0; i < 4 && !pl; i++) if (!strncmp(w, pre[i], strlen(pre[i]))) pl = strlen(pre[i]);
    if (!pl) return false;
    char *key = w + pl, *close = strchr(key, ')');
    if (!close) return false;
    *close = 0;
    char *path = strstr(key, "/<0;1>/*");
    if (!path) path = strstr(key, "/0/*");
    if (!path) path = strstr(key, "/1/*");
    if (path) *path = 0;
    char *x = key;
    if (*x == '[') { char *e = strchr(x, ']'); if (!e) return false; x = e + 1; }
    char std[120];
    if (strchr("yzuvYZUV", x[0])) {
        if (!xpub_standard(x, std, sizeof std)) return false;
    } else strlcpy_safe(std, x, sizeof std);
    snprintf(out, outlen, "%.*s%s", (int)(x - key), key, std);
    wipe(t, sizeof t);
    return true;
}

static bool cancelled(const job_t *j) { return j->gen != s_gen; }

// What kind of problem a failed call was, from its HTTP status and RPC error code.
static uint8_t why_of(const er_status_t *st)
{
    if (st->http < 0) return WHY_LQ_UNREACHABLE;
    if (st->http == 401) return WHY_LQ_LOGIN;
    if (st->http == 403) return WHY_LQ_DENIED;
    if (st->http == 503) return WHY_LQ_BUSY;               // work queue full
    if (st->code == -28) return WHY_LQ_STARTING;           // RPC_IN_WARMUP: "Loading block index..."
    return WHY_LQ_ERROR;
}

// Another scan is running on the node (one at a time, node-wide). Wait for it rather than abort it: it
// may belong to someone else. True when the node is free.
static bool wait_scan_slot(er_client_t *c, const job_t *j, char *err, size_t errlen)
{
    pb_log("liquid: the node is running another scan; waiting (asking every %d s, quietly)", LSYNC_BUSY_POLL_MS / 1000);
    er_quiet(c, true);
    for (int waited = 0; waited < LSYNC_BUSY_WAIT_MS; waited += LSYNC_BUSY_POLL_MS) {
        vTaskDelay(pdMS_TO_TICKS(LSYNC_BUSY_POLL_MS));
        if (cancelled(j)) return false;
        cJSON *r = NULL;
        er_status_t st;
        char e2[200];
        if (er_call(c, "scantxoutset", "[\"status\"]", 30, false, &r, e2, sizeof e2, &st)) {
            bool free_now = cJSON_IsNull(r);
            cJSON_Delete(r);
            if (free_now) { er_quiet(c, false); pb_log("liquid: the node's other scan has finished"); return true; }
        }
    }
    er_quiet(c, false);
    snprintf(err, errlen, "The Liquid node is busy with another scan. The device tries again in a few minutes.");
    return false;
}

static void add_coin(lsync_result_t *r, const centry_t *e)
{
    if (r->ncoins >= MAX_COINS) return;
    coin_t *k = &r->coins[r->ncoins++];
    char hx[65];
    liquid_hex32(e->txid, hx);
    k->chain = e->chain == 255 ? 0 : e->chain;
    k->idx = (uint16_t)e->index;
    k->sats = (int64_t)e->value;
    k->height = e->height;
    snprintf(k->addr, sizeof k->addr, "%s:%u", hx, (unsigned)e->vout);
}

static void run(job_t *j, lsync_result_t *r)
{
    char err[200] = "";
    er_status_t st;
    cJSON *res = NULL;
    er_client_t *c = NULL;
    unspent_t *us = NULL;
    ub_job_t *ub = NULL;
    liquid_desc_t *d = heap_caps_calloc(1, sizeof *d, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char base[200], params[700];
    r->id = j->id;
    r->key = j->key;
    r->next_idx = -1;
    r->why = WHY_LQ_ERROR;
    r->sync_permille = r->sync_block = -1;
    if (!d) { strcpy(r->error, "Out of memory"); goto out; }
    if (!liquid_desc_parse(j->text, false, d)) { strlcpy_safe(r->error, d->error, sizeof r->error); goto out; }
    if (!scan_base(j->text, base, sizeof base)) { strcpy(r->error, "The device could not turn this descriptor into one the node understands."); goto out; }

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    win_t w = *window_for(j->key, true);
    xSemaphoreGive(s_mtx);
    bool chain_on[2] = { !d->change_only, d->change_only || d->both_chains || j->scan_change };
    r->end[0] = w.end[0];
    r->end[1] = w.end[1];

    if (!(c = er_open(j->url, j->user, j->pass, err, sizeof err))) { strlcpy_safe(r->error, err, sizeof r->error); r->why = WHY_LQ_UNREACHABLE; goto out; }

    // 1. the node: reachable, the right chain, caught up
    if (!er_call(c, "getblockchaininfo", "[]", 30, false, &res, err, sizeof err, &st)) { strlcpy_safe(r->error, err, sizeof r->error); r->why = why_of(&st); goto out; }
    const cJSON *chain = cJSON_GetObjectItemCaseSensitive(res, "chain");
    const cJSON *ibd = cJSON_GetObjectItemCaseSensitive(res, "initialblockdownload");
    bool pruned = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(res, "pruned"));
    const char *want = d->testnet ? "liquidtestnet" : "liquidv1";
    if (cJSON_IsString(chain) && strcmp(chain->valuestring, want) != 0 && strstr(chain->valuestring, "regtest") == NULL) {
        snprintf(r->error, sizeof r->error, "The Liquid node is on %.40s, but this is a %s wallet.", chain->valuestring, d->testnet ? "Liquid testnet" : "Liquid");
        r->why = WHY_LQ_CHAIN;
        goto out;
    }
    if (cJSON_IsTrue(ibd)) {
        // a wait, not a fault: progress from verificationprogress, never blocks against the header count
        char words[64];
        er_sync_progress(res, &r->sync_permille, &r->sync_block, words, sizeof words);
        snprintf(r->error, sizeof r->error, "The Liquid node is still catching up with the chain (%s). The balance shows once it has.", words);
        r->why = WHY_LQ_SYNCING;
        goto out;
    }
    cJSON_Delete(res);
    res = NULL;
    if (cancelled(j)) goto out;

    // 2. the scan: plain wpkh / sh(wpkh) per chain, never ct(), slip77() or the blinding key
    int o = snprintf(params, sizeof params, "[\"start\",[");
    bool first = true;
    for (int ch = 0; ch < 2; ch++) {
        if (!chain_on[ch]) continue;
        o += snprintf(params + o, sizeof params - o, "%s{\"desc\":\"%s%s/%d/*)%s\",\"range\":[0,%d]}", first ? "" : ",",
                      d->script == LIQUID_ELWPKH ? "wpkh(" : "sh(wpkh(", base, ch, d->script == LIQUID_ELWPKH ? "" : ")", (int)w.end[ch]);
        first = false;
    }
    snprintf(params + o, sizeof params - o, "]]");
    bool ok = er_call(c, "scantxoutset", params, LSYNC_SCAN_TIMEOUT_S, true, &res, err, sizeof err, &st);
    if (!ok && st.code == -8 && strstr(err, "already in progress")) {
        if (!wait_scan_slot(c, j, err, sizeof err)) { if (!cancelled(j)) strlcpy_safe(r->error, err, sizeof r->error); r->why = WHY_LQ_BUSY; goto out; }
        ok = er_call(c, "scantxoutset", params, LSYNC_SCAN_TIMEOUT_S, true, &res, err, sizeof err, &st);
        if (!ok && st.code == -8 && strstr(err, "already in progress"))
            snprintf(err, sizeof err, "The Liquid node is busy with another scan. The device tries again in a few minutes.");
    }
    if (!ok) {
        r->why = why_of(&st);
        if (st.code == -8 && strstr(err, "busy with another scan")) r->why = WHY_LQ_BUSY;
        if (st.http < 0 && strstr(err, "did not answer")) {
            snprintf(err, sizeof err, "The Liquid node's scan took longer than %d minutes. It is tried again later.", LSYNC_SCAN_TIMEOUT_S / 60);
            r->why = WHY_LQ_ERROR;
        }
        strlcpy_safe(r->error, err, sizeof r->error);
        goto out;
    }
    wipe(params, sizeof params);
    if (cancelled(j)) goto out;
    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(res, "success"))) {
        strcpy(r->error, "The Liquid node stopped the scan before it finished. It is tried again later.");
        goto out;
    }
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(res, "height");
    r->height = cJSON_IsNumber(h) ? h->valueint : 0;
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(res, "unspents");
    int n = cJSON_GetArraySize(arr);
    us = heap_caps_calloc(n > 0 ? n : 1, sizeof *us, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ub = heap_caps_calloc(1, sizeof *ub, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!us || !ub) { strcpy(r->error, "Out of memory"); goto out; }
    int nu = 0, bad = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (nu >= LSYNC_MAX_UNSPENTS) { bad++; continue; }
        if (read_unspent(it, &us[nu])) nu++; else bad++;
    }
    cJSON_Delete(res);
    res = NULL;
    r->unspents = nu;

    // 3. each coin: from the cache, or from its transaction, unblinded on the device
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < s_ncache; i++) if (s_cache[i].key == j->key) s_cache[i].seen = 0;
    xSemaphoreGive(s_mtx);
    bool cache_changed = false;
    int pruned_n = 0, big_n = 0, unread_n = 0, fail_n = 0, ub_n = 0, ub_ms = 0;
    unsigned stack_unused = 0;
    char first_fail[160] = "";
    char memo_hash[65] = "";
    int memo_height = -1;
    uint8_t last_txid[32] = {0};
    const uint8_t *last_tx = NULL;          // the previous transaction, still in the client's buffer
    size_t last_len = 0;
    const uint8_t *lbtc = d->testnet ? LIQUID_TESTNET_LBTC_ASSET : LIQUID_LBTC_ASSET;
    memcpy(ub->master, d->master_blinding_key, 32);
    for (int i = 0; i < nu && !cancelled(j); i++) {
        unspent_t *u = &us[i];
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        centry_t *e = cache_find(j->key, u->txid, u->vout);
        if (e) e->seen = 1;
        xSemaphoreGive(s_mtx);
        if (e) continue;
        centry_t found = { .key = j->key, .vout = u->vout, .index = u->index, .chain = u->chain < 0 ? 255 : (uint8_t)u->chain, .height = u->height, .seen = 1 };
        memcpy(found.txid, u->txid, 32);
        if (u->expl_value && u->expl_asset) {
            found.kind = memcmp(u->asset, lbtc, 32) ? CK_OTHER : CK_LBTC;
            found.value = (uint64_t)u->value;
        } else {
            char txhex[65];
            liquid_hex32(u->txid, txhex);
            if (memo_height != u->height) {
                char p[24];
                snprintf(p, sizeof p, "[%d]", u->height);
                if (!er_call(c, "getblockhash", p, 30, false, &res, err, sizeof err, &st) || !cJSON_IsString(res)) {
                    fail_n++;
                    if (!first_fail[0]) strlcpy_safe(first_fail, err, sizeof first_fail);
                    cJSON_Delete(res);
                    res = NULL;
                    continue;
                }
                strlcpy_safe(memo_hash, res->valuestring, sizeof memo_hash);
                memo_height = u->height;
                cJSON_Delete(res);
                res = NULL;
            }
            const uint8_t *tx;
            size_t txlen;
            if (last_tx && !memcmp(last_txid, u->txid, 32)) {
                // another output of the transaction just read (the scan lists outputs by outpoint, so they are adjacent,
                // and no call has been made since: the getblockhash above was skipped for the same height)
                tx = last_tx;
                txlen = last_len;
            } else {
                char p[160];
                snprintf(p, sizeof p, "[\"%s\",false,\"%s\"]", txhex, memo_hash);
                last_tx = NULL;
                if (!er_call_hex(c, "getrawtransaction", p, 60, LSYNC_TX_MAX, &tx, &txlen, err, sizeof err, &st)) {
                    if (st.too_large) big_n++;
                    else if ((st.code == -1 && strstr(err, "not available")) || (pruned && strstr(err, "Block not available"))) pruned_n++;
                    else { fail_n++; if (!first_fail[0]) strlcpy_safe(first_fail, err, sizeof first_fail); }
                    continue;
                }
                r->fetched++;
                last_tx = tx;
                last_len = txlen;
                memcpy(last_txid, u->txid, 32);
            }
            ub->tx = tx;
            ub->len = txlen;
            ub->vout = u->vout;
            memcpy(ub->txid, u->txid, 32);
            memcpy(ub->script, u->script, u->script_len);
            ub->script_len = u->script_len;
            ub_job_t *jp = ub, *back = NULL;
            xQueueSend(s_ubq, &jp, portMAX_DELAY);
            xQueueReceive(s_ubdone, &back, portMAX_DELAY);
            ub_n++;
            ub_ms += ub->ms;
            stack_unused = ub->stack_unused;
            if (ub->rc == LIQUID_ERR_TX || ub->mismatch) {
                fail_n++;
                if (!first_fail[0]) snprintf(first_fail, sizeof first_fail, "%s", ub->mismatch ? "the node sent a different transaction than the one asked for" :
                                             "its transaction could not be read");
                continue;
            }
            if (ub->rc == LIQUID_OK) {
                found.kind = memcmp(ub->u.asset, lbtc, 32) ? CK_OTHER : CK_LBTC;
                found.value = ub->u.value;
            } else {
                found.kind = CK_UNREADABLE;           // the proof does not open with this wallet's key: it stays so
            }
        }
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        centry_t *ne = cache_add(j->key);
        if (ne) { *ne = found; cache_changed = true; }
        xSemaphoreGive(s_mtx);
    }
    wipe(ub->master, sizeof ub->master);
    if (cancelled(j)) goto out;

    // 4. add up what is ours, forget coins the scan no longer returns (spent), widen the window if needed
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < s_ncache;) {
        centry_t *e = &s_cache[i];
        if (e->key != j->key) { i++; continue; }
        if (!e->seen) { s_cache[i] = s_cache[--s_ncache]; cache_changed = true; continue; }
        if (e->kind == CK_LBTC) { r->confirmed += (int64_t)e->value; r->lbtc_coins++; add_coin(r, e); }
        else if (e->kind == CK_OTHER) r->other_assets++;
        else unread_n++;
        if (e->chain <= 1 && (int32_t)e->index > w.high[e->chain]) w.high[e->chain] = (int32_t)e->index;
        i++;
    }
    for (int i = 0; i < nu; i++) if (us[i].chain >= 0 && (int32_t)us[i].index > w.high[us[i].chain]) w.high[us[i].chain] = (int32_t)us[i].index;
    bool win_changed = false;
    for (int ch = 0; ch < 2; ch++) {
        if (chain_on[ch] && w.high[ch] > w.end[ch] - LSYNC_WIDEN_MARGIN) {
            w.end[ch] = w.high[ch] + LSYNC_WIDEN_STEP;
            r->widened = true;
        }
    }
    win_t *wp = window_for(j->key, true);
    if (memcmp(wp, &w, sizeof w)) { *wp = w; win_changed = true; }
    xSemaphoreGive(s_mtx);
    if (cache_changed) save_cache();
    if (win_changed) save_windows();
    r->unreadable = unread_n;
    r->end[0] = w.end[0];
    r->end[1] = w.end[1];
    r->ok = true;
    r->why = WHY_NONE;
    int missing = pruned_n + big_n + unread_n + fail_n + bad;
    if (missing) {
        r->incomplete = true;
        r->why = pruned_n ? WHY_LQ_PRUNED : WHY_LQ_ERROR;
        if (pruned_n) snprintf(r->error, sizeof r->error, "%d coin%s not counted: the Liquid node no longer has %s block (it is pruned). An unpruned node (prune=0) is needed.",
                               missing, missing == 1 ? "" : "s", pruned_n == 1 ? "its" : "their");
        else if (big_n) snprintf(r->error, sizeof r->error, "%d coin%s not counted: a transaction is over %d KB, too large for the device to read.",
                                 missing, missing == 1 ? "" : "s", LSYNC_TX_MAX / 1024);
        else if (unread_n) snprintf(r->error, sizeof r->error, "%d coin%s on this wallet's addresses could not be unblinded with its blinding key and %s not counted.",
                                    missing, missing == 1 ? "" : "s", missing == 1 ? "is" : "are");
        else snprintf(r->error, sizeof r->error, "%d coin%s not counted: %s", missing, missing == 1 ? "" : "s", first_fail[0] ? first_fail : "too many coins to read");
    }
    // 5. where to deposit: one past the highest receive index seen
    if (chain_on[0] && !d->change_only) {
        liquid_addr_t a;
        r->next_idx = w.high[0] + 1;
        if (liquid_address(d, 0, (uint32_t)r->next_idx, &a)) strlcpy_safe(r->next_addr, a.confidential, sizeof r->next_addr);
        wipe(&a, sizeof a);
    }
    pb_log("liquid: %d coins found, %d L-BTC = %lld sat, %d other asset, %d unreadable, %d not read, %d fetched, height %d",
           nu, r->lbtc_coins, (long long)r->confirmed, r->other_assets, unread_n, missing - unread_n, r->fetched, r->height);
    if (ub_n) pb_log("liquid: unblinded %d coin%s, %d ms each on average; worker stack %u bytes unused of %u",
                     ub_n, ub_n == 1 ? "" : "s", ub_ms / ub_n, stack_unused, (unsigned)LIQUID_UNBLIND_STACK);
out:
    if (cancelled(j)) r->cancelled = true;
    if (!r->ok && r->error[0]) pb_log("liquid: %s", r->error);
    cJSON_Delete(res);
    er_close(c);
    free(us);
    if (ub) { wipe(ub, sizeof *ub); free(ub); }
    if (d) { wipe(d, sizeof *d); free(d); }
}

static void scan_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t token;
        if (xQueueReceive(s_jobq, &token, portMAX_DELAY) != pdTRUE) continue;
        lsync_result_t *r = heap_caps_calloc(1, sizeof *r, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (r) run(s_job, r);
        pb_log("liquid: scan task stack %u bytes unused of %u", (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned)SCAN_STACK);
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        wipe(s_job, sizeof *s_job);
        if (r) { *s_result = *r; s_have_result = true; }
        s_busy = false;
        xSemaphoreGive(s_mtx);
        free(r);
        if (s_done) s_done();
    }
}

void lsync_init(void)
{
    if (s_mtx) return;
    s_mtx = xSemaphoreCreateMutex();
    s_jobq = xQueueCreate(1, sizeof(uint32_t));
    s_ubq = xQueueCreate(1, sizeof(ub_job_t *));
    s_ubdone = xQueueCreate(1, sizeof(ub_job_t *));
    s_job = heap_caps_calloc(1, sizeof *s_job, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_result = heap_caps_calloc(1, sizeof *s_result, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_cache = heap_caps_calloc(LSYNC_CACHE_RAM, sizeof(centry_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(s_mtx && s_jobq && s_ubq && s_ubdone && s_job && s_result && s_cache);
    load_state();
    xTaskCreatePinnedToCoreWithCaps(scan_task, "lqscan", SCAN_STACK, NULL, 3, NULL, 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    xTaskCreatePinnedToCoreWithCaps(unblind_task, "lqunblind", LIQUID_UNBLIND_STACK, NULL, 2, NULL, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

bool lsync_start(int id, uint32_t key, const char *text, const config_t *c)
{
    if (!s_mtx) return false;                       // lsync_init() not called
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_busy) { xSemaphoreGive(s_mtx); return false; }
    s_busy = true;
    s_have_result = false;
    memset(s_job, 0, sizeof *s_job);
    s_job->id = id;
    s_job->key = key;
    s_job->gen = ++s_gen;
    strlcpy_safe(s_job->text, text, sizeof s_job->text);
    strlcpy_safe(s_job->url, c->liquid_url, sizeof s_job->url);
    strlcpy_safe(s_job->user, c->liquid_user, sizeof s_job->user);
    strlcpy_safe(s_job->pass, c->liquid_pass, sizeof s_job->pass);
    s_job->scan_change = c->scan_change;
    xSemaphoreGive(s_mtx);
    uint32_t token = 1;
    xQueueSend(s_jobq, &token, portMAX_DELAY);
    return true;
}

bool lsync_busy(void) { return s_busy; }
void lsync_cancel(void) { if (s_busy) s_gen++; }
void lsync_on_done(void (*fn)(void)) { s_done = fn; }

bool lsync_take(lsync_result_t *out)
{
    if (!s_mtx) return false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool have = s_have_result;
    if (have) { *out = *s_result; s_have_result = false; wipe(s_result, sizeof *s_result); }
    xSemaphoreGive(s_mtx);
    return have;
}
