// Sync: check each source against its server and keep its own result. The totals are the sums.
//
// Each kind of source has three functions in KINDS[] below: prepare (read the text), scan (ask the server)
// and release (free what prepare made). A source is scanned when it is new or its text changed, when a
// setting it depends on changed, on the refresh interval, and again a minute after a failed check. A
// failed check keeps the last good numbers, so one source failing never blanks the others.
#include "sync.h"
#include "config.h"
#include "lsync.h"
#include "liquid.h"
#include "mempool.h"
#include "fx.h"
#include "net.h"
#include "app.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "nvs.h"

#define CACHE_PER_CHAIN 600          // derived addresses kept per chain, per descriptor source
#define MAX_INDEX 5000
#define RETRY_MS 60000               // a failed source is tried again after this
#define LIQUID_RETRY_MS (5 * 60000)  // Liquid: each try walks the node's whole UTXO set, so not more often than this
#define LIQUID_MIN_MS (5 * 60000)    // nor scheduled scans
#define OFFLINE_WAIT_MS 5000
#define BIT_FULL 1
#define BIT_CHANGED 2
#define BIT_LIQUID 4                 // a Liquid scan finished (from the lsync scan task)

typedef enum { SCAN_OK, SCAN_FAIL, SCAN_ABORT } scan_rc_t;

// What the sync task keeps for one source while it is in the settings. Owned by the sync task.
typedef struct {
    int id;                          // 0 = slot free
    uint32_t key;                    // source_key() this was prepared from
    source_kind_t kind;
    bool usable;                     // prepare succeeded: it can be scanned
    bool testnet;
    bool need_scan;                  // scan at the next chance
    bool server_down;                // set by scan: the server did not answer at all
    int64_t retry_at;                // ms since boot; 0 = no retry pending
    bool lq_busy;                    // Liquid: a background scan for this source is running
    int64_t lq_started;              // Liquid: when the last scan started (ms)
    wallet_desc_t *w;                // btc-desc
    char (*cache)[72];               // btc-desc: derived addresses, [chain * CACHE_PER_CHAIN + idx]
    char addr[96];                   // btc-addr
    void *priv;                      // for kinds that keep their own state (Liquid, later)
    uint8_t result;                  // since boot: RES_NONE (not checked yet), RES_OK or RES_FAIL
    int ac_saved[2];                 // btc-desc: addresses per chain in the stored address cache
} src_rt_t;
enum { RES_NONE, RES_OK, RES_FAIL };

typedef struct {
    // Reads the text. Fills st (what it describes, status and error when it cannot be used).
    // Returns true when the source can be scanned.
    bool (*prepare)(src_rt_t *rt, const source_cfg_t *s, const config_t *c, src_state_t *st);
    // Asks the server. Fills out's numbers on SCAN_OK, err on SCAN_FAIL. SCAN_ABORT when settings changed underneath.
    scan_rc_t (*scan)(src_rt_t *rt, const config_t *c, src_state_t *out, char *err, size_t errlen);
    // Frees what prepare made.
    void (*release)(src_rt_t *rt);
    // The server's network for this source ("" when it does not use the mempool server). For skipping a
    // server that is already known to be down in this pass.
    const char *(*server)(src_rt_t *rt, const config_t *c);
} kind_ops_t;

static app_state_t *s_state;
static SemaphoreHandle_t s_mtx;
static TaskHandle_t s_task;
static src_rt_t s_rt[MAX_SOURCES];       // slot k matches s_state->src[k]
static config_t *s_cfg, *s_cfg_now;
static volatile bool s_demo, s_reset;
static uint32_t s_scan_key;               // settings every scan depends on
static uint32_t s_price_key;
static uint32_t s_liquid_key;             // the Liquid node settings, and what decides which chains are scanned
static lsync_result_t *s_lqres;
static bool s_price_due;
static bool s_price_tried;                // the price was asked for since boot
static bool s_persist;                    // sleeping between refreshes: keep derived addresses in flash
static uint16_t s_restored;               // slots whose numbers came from sync_restore(), not yet prepared
static bool s_reconciled;                 // the slots have been brought in line with the settings at least once
static bool s_seen_online;                // a pass found Wi-Fi connected since boot
static sync_cycle_t s_cycle;              // under s_mtx: what this boot has checked, as of the end of the last pass
static int s_derived;
#ifdef SYNC_TEST_HOOKS
void (*sync_test_hook)(void);             // host tests: called in the middle of reconcile(), before a source is prepared
#endif
static int s_refresh_s;
static int64_t s_last_full = INT64_MIN / 2, s_next_full;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

const char *sync_status_name(sync_status_t s)
{
    switch (s) {
    case ST_STARTING: return "starting";
    case ST_SYNCING: return "syncing";
    case ST_OK: return "ok";
    case ST_OFFLINE: return "offline";
    case ST_PARTIAL: return "partial";
    case ST_WAITING: return "waiting";
    case ST_CONNECTING: return "connecting";
    case ST_REFRESHING: return "refreshing";
    default: return "nowallet";
    }
}

const char *sync_source_status_name(src_status_t s)
{
    switch (s) {
    case SS_WAITING: return "waiting";
    case SS_SYNCING: return "syncing";
    case SS_OK: return "ok";
    case SS_STALE: return "stale";
    case SS_FAILED: return "failed";
    case SS_INVALID: return "invalid";
    case SS_INCOMPLETE: return "incomplete";
    default: return "unsupported";
    }
}

const char *sync_why_name(uint8_t why)
{
    static const char *N[] = { "", "server", "liquid-not-set", "liquid-syncing", "liquid-starting", "liquid-busy", "liquid-unreachable",
                                "liquid-login", "liquid-denied", "liquid-chain", "liquid-pruned", "liquid-error" };
    return why < sizeof N / sizeof N[0] ? N[why] : "";
}

void sync_get(app_state_t *out)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    memcpy(out, s_state, sizeof *out);
    xSemaphoreGive(s_mtx);
}

void sync_request(void) { if (s_task) xTaskNotify(s_task, BIT_FULL, eSetBits); }
void sync_settings_changed(void) { if (s_task) xTaskNotify(s_task, BIT_CHANGED, eSetBits); }

/* ---------- reading results ---------- */
int sync_source_count(const config_t *c, const app_state_t *s)
{
    return (s->demo && c->nsources == 0) ? 1 : c->nsources;
}

const src_state_t *sync_result(const config_t *c, const app_state_t *s, int i)
{
    if (i < 0 || i >= sync_source_count(c, s) || i >= MAX_SOURCES) return NULL;
    if (s->demo) return s->src[i].id ? &s->src[i] : NULL;
    const source_cfg_t *src = &c->sources[i];
    uint32_t key = source_key(src);
    for (int k = 0; k < MAX_SOURCES; k++)
        if (s->src[k].id == src->id && s->src[k].key == key) return &s->src[k];
    return NULL;
}

void sync_totals(const config_t *c, const app_state_t *s, sync_totals_t *t)
{
    memset(t, 0, sizeof *t);
    int n = sync_source_count(c, s);
    for (int i = 0; i < n; i++) {
        const src_state_t *r = sync_result(c, s, i);
        if (!r) continue;
        if (r->status == SS_STALE || r->status == SS_FAILED) t->failing++;
        if (r->status == SS_INCOMPLETE) t->incomplete++;
        if (!r->have_data) continue;
        t->confirmed += r->confirmed;
        t->pending += r->pending;
        t->coins_confirmed += r->coins_confirmed;
        t->coins_pending += r->coins_pending;
        t->checked += r->checked;
        t->used += r->used;
        t->counted++;
    }
}

int sync_deposit_source(const config_t *c, const app_state_t *s)
{
    int n = sync_source_count(c, s);
    for (int i = 0; i < n; i++) {
        const src_state_t *r = sync_result(c, s, i);
        if (r && r->next_addr[0] && r->status != SS_INVALID) return i;
    }
    return -1;
}

/* ---------- helpers for scans ---------- */
static uint32_t hash_str(uint32_t h, const char *s)
{
    for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
    h ^= '|'; h *= 16777619u;
    return h;
}

// Settings that every Bitcoin scan depends on. When they change, every source is checked again.
static uint32_t scan_key(const config_t *c)
{
    char n[24];
    uint32_t h = 2166136261u;
    h = hash_str(h, c->url); h = hash_str(h, c->network); h = hash_str(h, c->tls); h = hash_str(h, c->ca_pem);
    snprintf(n, sizeof n, "%d/%d", c->gap_limit, c->scan_change);
    return hash_str(h, n);
}

static uint32_t liquid_key(const config_t *c)
{
    uint32_t h = 2166136261u;
    h = hash_str(h, c->liquid_url); h = hash_str(h, c->liquid_user); h = hash_str(h, c->liquid_pass);
    return hash_str(h, c->scan_change ? "1" : "0");
}

static uint32_t price_key(const config_t *c)
{
    uint32_t h = 2166136261u;
    h = hash_str(h, c->url); h = hash_str(h, c->network); h = hash_str(h, c->tls); h = hash_str(h, c->ca_pem);
    h = hash_str(h, c->fiat);
    h = hash_str(h, config_wants_price(c) ? "1" : "0");     // fiat off: a price display or the Price face still needs it
    return hash_str(h, c->fx_url);
}

static const char *net_title(const char *n)
{
    return !strcmp(n, "testnet4") ? "Testnet4" : !strcmp(n, "signet") ? "Signet" : "Mainnet";
}

// The mempool network for a Bitcoin source: the Mempool tab's choice, or the source's own on "auto".
static const char *btc_net(const config_t *c, bool testnet, char *err, size_t errlen)
{
    if (!strcmp(c->network, "auto")) return testnet ? "testnet4" : "mainnet";
    bool test_setting = strcmp(c->network, "mainnet") != 0;
    if (test_setting != testnet) {
        snprintf(err, errlen, "This is a %s wallet, but the Mempool tab is set to %s. Choose \"Match each wallet\" there.",
                 testnet ? "testnet" : "mainnet", net_title(c->network));
        return NULL;
    }
    return c->network;
}

// After each address: shows progress, and says whether the scan should stop because what it is
// scanning was changed or removed meanwhile (any other change can wait for the scan to finish).
static bool scan_tick(src_rt_t *rt, int checked, uint32_t *gen)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_state->progress = checked;
    xSemaphoreGive(s_mtx);
    if (checked % 8 == 0) ui_request();
    if (config_generation() == *gen) return true;
    *gen = config_generation();
    config_snapshot(s_cfg_now);
    const source_cfg_t *s = config_source(s_cfg_now, rt->id);
    return s && source_key(s) == rt->key && scan_key(s_cfg_now) == s_scan_key && !s_demo;
}

// Adds the unspent outputs of one address to out->coins.
static void add_coins(mp_client_t *m, const char *addr, int chain, int idx, src_state_t *out)
{
    if (out->ncoins >= MAX_COINS) return;
    cJSON *arr = mp_utxos(m, addr);
    const cJSON *u;
    cJSON_ArrayForEach(u, arr) {
        if (out->ncoins >= MAX_COINS) break;
        const cJSON *val = cJSON_GetObjectItemCaseSensitive(u, "value");
        const cJSON *stt = cJSON_GetObjectItemCaseSensitive(u, "status");
        const cJSON *bh = cJSON_GetObjectItemCaseSensitive(stt, "block_height");
        const cJSON *cf = cJSON_GetObjectItemCaseSensitive(stt, "confirmed");
        coin_t *k = &out->coins[out->ncoins++];
        k->chain = chain; k->idx = idx;
        k->sats = cJSON_IsNumber(val) ? (int64_t)val->valuedouble : 0;
        k->height = (cJSON_IsTrue(cf) && cJSON_IsNumber(bh)) ? bh->valueint : 0;
        strlcpy_safe(k->addr, addr, sizeof k->addr);
    }
    cJSON_Delete(arr);
}

static mp_client_t *open_btc(src_rt_t *rt, const config_t *c, int *tip, char *err, size_t errlen)
{
    const char *net = btc_net(c, rt->testnet, err, errlen);
    if (!net) return NULL;
    mp_client_t *m = mp_open(c->url, net, c->tls, c->ca_pem, err, errlen);
    if (!m) return NULL;
    if (!mp_tip_height(m, tip)) {
        strlcpy_safe(err, mp_last_error(m), errlen);
        rt->server_down = mp_last_status(m) < 0;
        mp_close(m);
        return NULL;
    }
    return m;
}

static const char *server_btc(src_rt_t *rt, const config_t *c)
{
    char err[160];
    const char *n = btc_net(c, rt->testnet, err, sizeof err);
    return n ? n : "";
}

/* ---------- btc-desc: a descriptor or bare extended key, scanned to the gap limit ---------- */
static bool address_of(src_rt_t *rt, int chain, int idx, char *out, size_t n)
{
    if (idx < CACHE_PER_CHAIN && rt->cache) {
        char *slot = rt->cache[chain * CACHE_PER_CHAIN + idx];
        if (!slot[0]) {
            s_derived++;
            if (!wallet_address(rt->w, chain, idx, slot, 72)) { slot[0] = 0; return false; }
        }
        strlcpy_safe(out, slot, n);
        return true;
    }
    s_derived++;
    return wallet_address(rt->w, chain, idx, out, n);
}

/* The derived addresses of a descriptor wallet, kept in flash while the device sleeps between refreshes, so a
   wake does not derive them again (each takes a noticeable fraction of a second). Written only when more
   addresses were derived than are stored, which happens as the wallet is used, not on every wake. */
#define AC_MAX_PER_CHAIN 120
#define AC_MAX_BYTES 7000
typedef struct { uint32_t key; uint16_t n[2]; } ac_head_t;

static void ac_name(const src_rt_t *rt, char *name) { snprintf(name, 12, "ac%d", rt->id); }

static void ac_load(src_rt_t *rt)
{
    rt->ac_saved[0] = rt->ac_saved[1] = 0;
    if (!s_persist || !rt->cache) return;
    char name[12];
    ac_name(rt, name);
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = 0;
    char *b = NULL;
    if (nvs_get_blob(h, name, NULL, &len) == ESP_OK && len > sizeof(ac_head_t) && (b = malloc(len)) && nvs_get_blob(h, name, b, &len) == ESP_OK) {
        ac_head_t hd;
        memcpy(&hd, b, sizeof hd);
        const char *p = b + sizeof hd, *end = b + len;
        if (hd.key == rt->key && hd.n[0] <= AC_MAX_PER_CHAIN && hd.n[1] <= AC_MAX_PER_CHAIN) {
            int ok = 1;
            for (int ch = 0; ch < 2 && ok; ch++)
                for (int i = 0; i < hd.n[ch]; i++) {
                    size_t l = strnlen(p, end - p);
                    if (p + l >= end || l >= 72) { ok = 0; break; }
                    memcpy(rt->cache[ch * CACHE_PER_CHAIN + i], p, l + 1);
                    p += l + 1;
                }
            if (ok) { rt->ac_saved[0] = hd.n[0]; rt->ac_saved[1] = hd.n[1]; }
            else memset(rt->cache, 0, 2 * CACHE_PER_CHAIN * 72);
        }
    }
    free(b);
    nvs_close(h);
}

static void ac_save(src_rt_t *rt)
{
    if (!s_persist || !rt->cache) return;
    int n[2];
    for (int ch = 0; ch < 2; ch++) {
        n[ch] = 0;
        while (n[ch] < AC_MAX_PER_CHAIN && rt->cache[ch * CACHE_PER_CHAIN + n[ch]][0]) n[ch]++;
    }
    if (n[0] <= rt->ac_saved[0] && n[1] <= rt->ac_saved[1]) return;          // nothing new
    char *b = malloc(AC_MAX_BYTES);
    if (!b) return;
    ac_head_t hd = { rt->key, { 0, 0 } };
    size_t o = sizeof hd;
    for (int ch = 0; ch < 2; ch++)
        for (int i = 0; i < n[ch]; i++) {
            size_t l = strlen(rt->cache[ch * CACHE_PER_CHAIN + i]) + 1;
            if (o + l > AC_MAX_BYTES) break;
            memcpy(b + o, rt->cache[ch * CACHE_PER_CHAIN + i], l);
            o += l;
            hd.n[ch]++;
        }
    memcpy(b, &hd, sizeof hd);
    char name[12];
    ac_name(rt, name);
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, name, b, o) == ESP_OK && nvs_commit(h) == ESP_OK) { rt->ac_saved[0] = hd.n[0]; rt->ac_saved[1] = hd.n[1]; }
        nvs_close(h);
    }
    free(b);
}

static bool prepare_btc_desc(src_rt_t *rt, const source_cfg_t *s, const config_t *c, src_state_t *st)
{
    rt->w = heap_caps_calloc(1, sizeof *rt->w, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!rt->w) { strcpy(st->error, "Out of memory"); st->status = SS_INVALID; return false; }
    desc_parse(s->text, s->script_type, rt->w);
    if (!rt->w->ok) {
        strlcpy_safe(st->error, rt->w->error, sizeof st->error);
        st->status = SS_INVALID;
        pb_log("source %d: %s", s->id, rt->w->error);
        return false;
    }
    rt->cache = heap_caps_calloc(2 * CACHE_PER_CHAIN, 72, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);   // works without, only slower
    ac_load(rt);
    const wallet_desc_t *w = rt->w;
    rt->testnet = st->testnet = w->testnet;
    st->script = w->script;
    st->both_chains = w->both_chains;
    st->change_only = w->change_only;
    if (!w->change_only) { address_of(rt, 0, 0, st->check_addr[0], 72); address_of(rt, 0, 1, st->check_addr[1], 72); }
    if (w->both_chains || w->change_only || c->scan_change) address_of(rt, 1, 0, st->check_addr[2], 72);
    pb_log("source %d: %s %s, first address %s", s->id, script_name(w->script), w->testnet ? "testnet" : "mainnet",
           st->check_addr[0][0] ? st->check_addr[0] : st->check_addr[2]);
    return true;
}

static void release_btc_desc(src_rt_t *rt)
{
    free(rt->w);
    free(rt->cache);
    rt->w = NULL;
    rt->cache = NULL;
}

static scan_rc_t scan_btc_desc(src_rt_t *rt, const config_t *c, src_state_t *out, char *err, size_t errlen)
{
    int tip = 0;
    mp_client_t *m = open_btc(rt, c, &tip, err, errlen);
    if (!m) return SCAN_FAIL;
    const wallet_desc_t *w = rt->w;
    scan_rc_t rc = SCAN_FAIL;
    int checked = 0, used = 0, next_idx = 0, utxo_c = 0, utxo_p = 0;
    int64_t conf = 0, pend = 0;
    uint32_t gen = config_generation();
    out->ncoins = 0;

    int chains[2], nchains = 0;
    if (w->change_only) chains[nchains++] = 1;
    else {
        chains[nchains++] = 0;
        if (w->both_chains || c->scan_change) chains[nchains++] = 1;
    }
    for (int ci = 0; ci < nchains; ci++) {
        int ch = chains[ci], run = 0, last = -1;
        for (int i = 0; run < c->gap_limit && i < MAX_INDEX; i++) {
            char addr[72];
            if (!address_of(rt, ch, i, addr, sizeof addr)) { snprintf(err, errlen, "Could not derive address %d/%d", ch, i); goto done; }
            mp_addr_stats_t st;
            if (!mp_address(m, addr, &st)) { strlcpy_safe(err, mp_last_error(m), errlen); rt->server_down = mp_last_status(m) < 0; goto done; }
            checked++;
            if (st.tx_count + st.m_tx_count > 0) {
                used++; run = 0; last = i;
                conf += st.funded - st.spent;
                pend += st.m_funded - st.m_spent;
                utxo_c += st.utxo_count;
                utxo_p += st.m_utxo_delta;
                if (st.utxo_count > 0 || st.m_funded > 0) add_coins(m, addr, ch, i, out);
            } else {
                run++;
            }
            if (!scan_tick(rt, checked, &gen)) { rc = SCAN_ABORT; goto done; }
        }
        if (ch == 0) next_idx = last + 1;
    }
    out->confirmed = conf;
    out->pending = pend;
    out->coins_confirmed = utxo_c;
    out->coins_pending = utxo_p;
    out->checked = checked;
    out->used = used;
    out->tip = tip;
    out->next_idx = w->change_only ? -1 : next_idx;
    out->next_addr[0] = 0;
    if (!w->change_only) address_of(rt, 0, next_idx, out->next_addr, sizeof out->next_addr);
    out->check_addr[2][0] = 0;
    if (w->both_chains || w->change_only || c->scan_change) address_of(rt, 1, 0, out->check_addr[2], 72);
    rc = SCAN_OK;
done:
    mp_close(m);
    ac_save(rt);
    return rc;
}

/* ---------- btc-addr: one address ---------- */
static bool prepare_btc_addr(src_rt_t *rt, const source_cfg_t *s, const config_t *c, src_state_t *st)
{
    btc_addr_t a;
    if (!addr_parse(s->text, &a)) {
        strlcpy_safe(st->error, a.error, sizeof st->error);
        st->status = SS_INVALID;
        pb_log("source %d: %s", s->id, a.error);
        return false;
    }
    strlcpy_safe(rt->addr, a.addr, sizeof rt->addr);
    rt->testnet = st->testnet = a.testnet;
    strlcpy_safe(st->check_addr[0], a.addr, sizeof st->check_addr[0]);
    strlcpy_safe(st->next_addr, a.addr, sizeof st->next_addr);
    st->next_idx = -1;
    pb_log("source %d: single %s address %s", s->id, a.testnet ? "testnet" : "mainnet", a.addr);
    return true;
}

static void release_nothing(src_rt_t *rt) { (void)rt; }

static scan_rc_t scan_btc_addr(src_rt_t *rt, const config_t *c, src_state_t *out, char *err, size_t errlen)
{
    int tip = 0;
    mp_client_t *m = open_btc(rt, c, &tip, err, errlen);
    if (!m) return SCAN_FAIL;
    mp_addr_stats_t st;
    if (!mp_address(m, rt->addr, &st)) {
        strlcpy_safe(err, mp_last_error(m), errlen);
        rt->server_down = mp_last_status(m) < 0;
        mp_close(m);
        return SCAN_FAIL;
    }
    out->ncoins = 0;
    if (st.utxo_count > 0 || st.m_funded > 0) add_coins(m, rt->addr, 0, 0, out);
    mp_close(m);
    out->confirmed = st.funded - st.spent;
    out->pending = st.m_funded - st.m_spent;
    out->coins_confirmed = st.utxo_count;
    out->coins_pending = st.m_utxo_delta;
    out->checked = 1;
    out->used = st.tx_count + st.m_tx_count > 0;
    out->tip = tip;
    strlcpy_safe(out->next_addr, rt->addr, sizeof out->next_addr);
    out->next_idx = -1;
    uint32_t gen = config_generation() - 1;     // always look: the address may have been edited meanwhile
    return scan_tick(rt, 1, &gen) ? SCAN_OK : SCAN_ABORT;
}

/* ---------- liquid: scanned in the background by lsync.c ----------
   prepare reads the descriptor for the check and deposit addresses; the scan itself is started by
   start_liquid() and its result taken by drain_liquid(), so a slow node never holds up the other sources. */
static bool prepare_liquid(src_rt_t *rt, const source_cfg_t *s, const config_t *c, src_state_t *st)
{
    liquid_desc_t *d = heap_caps_calloc(1, sizeof *d, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!d) { strcpy(st->error, "Out of memory"); st->status = SS_INVALID; return false; }
    if (!liquid_desc_parse(s->text, false, d)) {
        strlcpy_safe(st->error, d->error, sizeof st->error);
        st->status = SS_INVALID;
        pb_log("source %d: %s", s->id, d->error);
        free(d);
        return false;
    }
    rt->testnet = st->testnet = d->testnet;
    st->both_chains = d->both_chains;
    st->change_only = d->change_only;
    int end[2], high[2];
    lsync_window(rt->key, end, high);
    st->lq_end[0] = end[0];
    st->lq_end[1] = end[1];
    liquid_addr_t *a = heap_caps_calloc(1, sizeof *a, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (a) {
        if (!d->change_only) {
            if (liquid_address(d, 0, 0, a)) strlcpy_safe(st->check_addr[0], a->confidential, sizeof st->check_addr[0]);
            if (liquid_address(d, 0, 1, a)) strlcpy_safe(st->check_addr[1], a->confidential, sizeof st->check_addr[1]);
            st->next_idx = high[0] + 1;
            if (liquid_address(d, 0, (uint32_t)st->next_idx, a)) strlcpy_safe(st->next_addr, a->confidential, sizeof st->next_addr);
        }
        if ((d->both_chains || d->change_only || c->scan_change) && liquid_address(d, 1, 0, a))
            strlcpy_safe(st->check_addr[2], a->confidential, sizeof st->check_addr[2]);
        memset(a, 0, sizeof *a);
        free(a);
    }
    memset(d, 0, sizeof *d);                 // holds the master blinding key
    free(d);
    pb_log("source %d: Liquid %s wallet", s->id, rt->testnet ? "testnet" : "mainnet");
    return true;
}

static const char *server_none(src_rt_t *rt, const config_t *c) { (void)rt; (void)c; return ""; }

static const kind_ops_t KINDS[SRC_KINDS] = {
    [SRC_BTC_DESC] = { prepare_btc_desc, scan_btc_desc, release_btc_desc, server_btc },
    [SRC_BTC_ADDR] = { prepare_btc_addr, scan_btc_addr, release_nothing, server_btc },
    [SRC_LIQUID]   = { prepare_liquid, NULL, release_nothing, server_none },   // scanned by start_liquid()
};

/* ---------- the loop ---------- */
static int slot_of(int id)
{
    for (int k = 0; k < MAX_SOURCES; k++) if (id && s_rt[k].id == id) return k;
    return -1;
}

static void forget_slot(int k)
{
    if (s_rt[k].lq_busy) lsync_cancel();     // its background scan would be thrown away anyway
    if (s_rt[k].id && s_rt[k].kind > SRC_NONE && s_rt[k].kind < SRC_KINDS) KINDS[s_rt[k].kind].release(&s_rt[k]);
    memset(&s_rt[k], 0, sizeof s_rt[k]);
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    memset(&s_state->src[k], 0, sizeof s_state->src[k]);
    s_cycle.fresh &= ~(1u << k);
    xSemaphoreGive(s_mtx);
}

// Brings the slots in line with the settings: drops removed sources, prepares new or re-pasted ones, and
// marks what needs a scan because a setting it depends on changed.
static void reconcile(const config_t *c)
{
    s_persist = c->sleep && !strcmp(c->power, "battery");
    for (int k = 0; k < MAX_SOURCES; k++)
        if (s_rt[k].id && !config_source(c, s_rt[k].id)) { pb_log("source %d: removed", s_rt[k].id); forget_slot(k); }
    src_state_t *fresh = NULL;
    for (int i = 0; i < c->nsources; i++) {
        const source_cfg_t *s = &c->sources[i];
        int k = slot_of(s->id);
        uint32_t key = source_key(s);
        if (k < 0) {
            // remembered through sleep: the same slot, so its numbers stay where the faces find them
            for (k = 0; k < MAX_SOURCES; k++)
                if (!s_rt[k].id && (s_restored & (1u << k)) && s_state->src[k].id == s->id && s_state->src[k].key == key) break;
            if (k >= MAX_SOURCES) for (k = 0; k < MAX_SOURCES && (s_rt[k].id || (s_restored & (1u << k))); k++) {}
            if (k >= MAX_SOURCES) for (k = 0; k < MAX_SOURCES && s_rt[k].id; k++) {}
            if (k >= MAX_SOURCES) continue;
        }
        if (s_rt[k].id == s->id && s_rt[k].key == key) continue;
        // new, or its text changed: a different wallet, so its old numbers go
        if (s_rt[k].id) forget_slot(k);
        if (!fresh) fresh = heap_caps_malloc(sizeof *fresh, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!fresh) return;
        memset(fresh, 0, sizeof *fresh);
        src_rt_t *rt = &s_rt[k];
        rt->id = s->id;
        rt->key = key;
        rt->kind = source_kind_from_id(s->kind);
        fresh->id = s->id;
        fresh->key = key;
        fresh->kind = rt->kind;
        fresh->next_idx = -1;
        fresh->status = SS_WAITING;
#ifdef SYNC_TEST_HOOKS
        if (sync_test_hook) sync_test_hook();
#endif
        if (rt->kind == SRC_NONE) { fresh->status = SS_INVALID; strcpy(fresh->error, "This firmware does not know this kind of wallet."); }
        else rt->usable = KINDS[rt->kind].prepare(rt, s, c, fresh) && (KINDS[rt->kind].scan || rt->kind == SRC_LIQUID);
        rt->need_scan = rt->usable;
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        const src_state_t *was = &s_state->src[k];
        if ((s_restored & (1u << k)) && was->id == s->id && was->key == key && rt->usable) {
            // the numbers from before the sleep stay until this wallet has been checked again
            fresh->have_data = was->have_data;
            fresh->last_good = was->last_good;
            fresh->confirmed = was->confirmed;
            fresh->pending = was->pending;
            fresh->coins_confirmed = was->coins_confirmed;
            fresh->coins_pending = was->coins_pending;
            fresh->checked = was->checked;
            fresh->used = was->used;
            fresh->tip = was->tip;
            if (was->next_addr[0]) { strlcpy_safe(fresh->next_addr, was->next_addr, sizeof fresh->next_addr); fresh->next_idx = was->next_idx; }
            fresh->status = was->status;
            fresh->why = was->why;
            fresh->sync_permille = was->sync_permille;
            fresh->sync_block = was->sync_block;
            strlcpy_safe(fresh->error, was->error, sizeof fresh->error);
        }
        s_restored &= ~(1u << k);
        s_state->src[k] = *fresh;
        xSemaphoreGive(s_mtx);
    }
    free(fresh);
    if (s_restored) {
        // remembered wallets no longer in the settings
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        for (int k = 0; k < MAX_SOURCES; k++) if ((s_restored & (1u << k)) && !s_rt[k].id) memset(&s_state->src[k], 0, sizeof s_state->src[k]);
        s_restored = 0;
        xSemaphoreGive(s_mtx);
    }

    uint32_t sk = scan_key(c);
    if (sk != s_scan_key) {
        for (int k = 0; k < MAX_SOURCES; k++) if (s_rt[k].usable && s_rt[k].kind != SRC_LIQUID) s_rt[k].need_scan = true;
        s_scan_key = sk;
    }
    uint32_t lk = liquid_key(c);
    if (lk != s_liquid_key) {
        bool any = false;
        for (int k = 0; k < MAX_SOURCES; k++) if (s_rt[k].usable && s_rt[k].kind == SRC_LIQUID) { s_rt[k].need_scan = true; any |= s_rt[k].lq_busy; }
        if (any) lsync_cancel();               // a scan with the old node settings: start again with the new ones
        s_liquid_key = lk;
    }
    uint32_t pk = price_key(c);
    if (pk != s_price_key) { s_price_key = pk; s_price_due = true; }
    if (c->refresh_seconds != s_refresh_s) {
        s_refresh_s = c->refresh_seconds;
        s_next_full = s_last_full + (int64_t)s_refresh_s * 1000;
    }
    s_reconciled = true;                   // only now is it known which sources there are to check
}

// Works out the device's overall status from the sources'. net: NET_UP, NET_JOINING (Wi-Fi still on its first
// try since the start: "connecting", not "offline") or NET_DOWN (it failed, or was lost after joining).
enum { NET_DOWN, NET_UP, NET_JOINING };
static void update_overall(const config_t *c, int net)
{
    int usable = 0, failing = 0, soft = 0, waits = 0, have = 0, first_fail = -1, first_soft = -1, first_wait = -1, first_invalid = -1;
    int pending = 0;                         // no result since this start: neither fine nor failed yet
    time_t oldest = 0;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < c->nsources; i++) {
        int k = slot_of(c->sources[i].id);
        if (k < 0) continue;
        const src_state_t *st = &s_state->src[k];
        // invalid text, or a Liquid wallet with no node set and nothing counted yet: not something to wait for
        if (!s_rt[k].usable || (st->status == SS_UNSUPPORTED && !st->have_data)) {
            if ((st->status == SS_INVALID || st->status == SS_UNSUPPORTED) && first_invalid < 0) first_invalid = i;
            continue;
        }
        usable++;
        if (st->have_data) { have++; if (!oldest || st->last_good < oldest) oldest = st->last_good; }
        if (s_rt[k].result == RES_NONE) { pending++; continue; }   // what it said before this start is not news
        bool down = st->status == SS_STALE || st->status == SS_FAILED;
        if (down && WHY_IS_WAIT(st->why)) { waits++; if (first_wait < 0) first_wait = i; }      // waiting on its node
        else if (down) { failing++; if (first_fail < 0) first_fail = i; }
        if (st->status == SS_INCOMPLETE) { soft++; if (first_soft < 0) first_soft = i; }
    }
    sync_status_t was = s_state->status;
    char before[sizeof s_state->error];
    strcpy(before, s_state->error);
    s_state->wallet_ok = usable > 0;
    s_state->have_data = have > 0;
    s_state->last_sync = oldest;
    s_state->error[0] = 0;
    if (!usable) {
        s_state->status = ST_NOWALLET;
        if (first_invalid >= 0) strlcpy_safe(s_state->error, s_state->src[slot_of(c->sources[first_invalid].id)].error, sizeof s_state->error);
    } else if (net == NET_JOINING) {
        s_state->status = ST_CONNECTING;                 // the panel: "CONNECTING TO WI-FI", the remembered numbers kept
    } else if (net == NET_DOWN) {
        s_state->status = ST_OFFLINE;                    // it really failed (or was lost): "NO WI-FI"
        strcpy(s_state->error, "Wi-Fi is not connected");
    } else if (pending) {
        s_state->status = ST_REFRESHING;                 // "REFRESHING" until every wallet has a result from this start
    } else if (failing && failing + waits == usable) {
        s_state->status = ST_OFFLINE;
        strlcpy_safe(s_state->error, s_state->src[slot_of(c->sources[first_fail].id)].error, sizeof s_state->error);
    } else if (failing || soft) {
        const source_cfg_t *f = &c->sources[failing ? first_fail : first_soft];
        s_state->status = ST_PARTIAL;
        snprintf(s_state->error, sizeof s_state->error, "%s: %s", f->label[0] ? f->label : source_default_label(source_kind_from_id(f->kind)),
                 s_state->src[slot_of(f->id)].error);
    } else if (waits) {
        // nothing broken: a Liquid node is syncing, starting or busy. Not "offline" anywhere.
        s_state->status = ST_WAITING;
        strlcpy_safe(s_state->error, s_state->src[slot_of(c->sources[first_wait].id)].error, sizeof s_state->error);
    } else {
        s_state->status = have ? ST_OK : ST_STARTING;
    }
    bool changed = was != s_state->status || strcmp(before, s_state->error) != 0;
    xSemaphoreGive(s_mtx);
    if (changed) ui_request();
}

// Checks one source and keeps its result. down_net is the network whose server did not answer in this
// pass: other sources on it fail straight away instead of waiting for the same timeout again.
static scan_rc_t run_scan(const config_t *c, int k, char *down_net, char *down_err, size_t down_len)
{
    src_rt_t *rt = &s_rt[k];
    src_state_t *res = heap_caps_malloc(sizeof *res, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!res) return SCAN_FAIL;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    src_status_t before = s_state->src[k].status;
    *res = s_state->src[k];
    s_state->src[k].status = SS_SYNCING;
    s_state->status = ST_SYNCING;
    s_state->syncing_id = rt->id;
    s_state->progress = 0;
    s_state->progress_of = s_state->src[k].have_data ? s_state->src[k].checked : 0;
    xSemaphoreGive(s_mtx);
    ui_request();

    char err[160] = "";
    const char *server = KINDS[rt->kind].server(rt, c);
    scan_rc_t rc;
    if (down_net[0] && !strcmp(server, down_net)) {
        strlcpy_safe(err, down_err, sizeof err);
        rc = SCAN_FAIL;
    } else {
        rt->server_down = false;
        rc = KINDS[rt->kind].scan(rt, c, res, err, sizeof err);
        if (rc == SCAN_FAIL && rt->server_down && server[0]) { strlcpy_safe(down_net, server, 12); strlcpy_safe(down_err, err, down_len); }
    }

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    src_state_t *st = &s_state->src[k];
    bool mine = st->id == rt->id && st->key == rt->key && !s_demo;
    if (mine && rc == SCAN_OK) {
        *st = *res;
        st->have_data = true;
        st->last_good = time(NULL);
        st->status = SS_OK;
        st->error[0] = 0;
        st->why = WHY_NONE;
    } else if (mine && rc == SCAN_FAIL) {
        st->status = st->have_data ? SS_STALE : SS_FAILED;
        strlcpy_safe(st->error, err, sizeof st->error);
        st->why = WHY_SERVER;
    } else if (mine) {
        st->status = before == SS_SYNCING ? SS_WAITING : before;
    }
    if (mine && rc != SCAN_ABORT) s_cycle.fresh |= 1u << k;   // with the result, so sync_settle() never sees one without the other
    s_state->syncing_id = 0;
    s_state->progress = 0;
    xSemaphoreGive(s_mtx);

    if (rc != SCAN_ABORT) rt->result = rc == SCAN_OK ? RES_OK : RES_FAIL;
    if (rc == SCAN_OK) {
        rt->need_scan = false;
        rt->retry_at = 0;
        pb_log("source %d: %d addresses, %d used, %lld sat confirmed, %lld unconfirmed, tip %d", rt->id, res->checked, res->used,
               (long long)res->confirmed, (long long)res->pending, res->tip);
    } else if (rc == SCAN_FAIL) {
        rt->need_scan = false;
        rt->retry_at = now_ms() + RETRY_MS;
        pb_log("source %d failed: %s", rt->id, err);
    }
    free(res);
    ui_request();
    return rc;
}

// Price, fee and block height, from the server of the first Bitcoin source (mainnet when there is none).
static void fetch_price(const config_t *c, const char *down_net)
{
    s_price_due = false;
    s_price_tried = true;
    char err[160] = "";
    const char *net = NULL;
    for (int i = 0; i < c->nsources && !net; i++) {
        int k = slot_of(c->sources[i].id);
        if (k >= 0 && s_rt[k].usable && KINDS[s_rt[k].kind].server == server_btc) net = btc_net(c, s_rt[k].testnet, err, sizeof err);
    }
    if (!net) net = strcmp(c->network, "auto") ? c->network : "mainnet";
    if (down_net[0] && !strcmp(net, down_net)) return;           // already known to be unreachable
    mp_client_t *m = mp_open(c->url, net, c->tls, c->ca_pem, err, sizeof err);
    if (!m) return;
    int tip = 0;
    if (!mp_tip_height(m, &tip)) { pb_log("price: %s", mp_last_error(m)); mp_close(m); return; }
    double price = 0, usd = 0, rate = 0;
    int fee = 0;
    bool nzd = !strcmp(c->fiat, "NZD"), fiat = strcmp(c->fiat, "off") != 0;
    char fx_date[12] = "";
    // One answer has every currency: the US dollar price for the price display comes with the fiat one.
    // Mempool has no NZD price: NZD is the instance's USD price times a USD to NZD rate (see fx.c).
    // With fiat off, the price is asked for only when the display shows it (then in US dollars).
    if (nzd || (!fiat && config_wants_price(c))) { double p; if (!mp_prices(m, "USD", &p, &usd)) pb_log("price: %s", mp_last_error(m)); }
    else if (fiat && !mp_prices(m, c->fiat, &price, &usd)) pb_log("price: %s", mp_last_error(m));
    mp_fee(m, &fee);
    mp_close(m);    // done with the server; do not hold its connection open during the public request below
    if (nzd) {
        if (!fx_usd_rate(c->fx_url, "NZD", &rate, fx_date, sizeof fx_date))
            pb_log("price: no NZD price, there is no USD to NZD rate yet (%s)", fx_last_error()[0] ? fx_last_error() : "not fetched");
        else if (usd > 0) price = usd * rate;
        else pb_log("price: no NZD price, the server gave no USD price");
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_state->tip = tip;
    s_state->price = price;
    s_state->price_usd = usd;
    strlcpy_safe(s_state->price_cur, c->fiat, sizeof s_state->price_cur);
    strlcpy_safe(s_state->fx_cur, nzd ? "NZD" : "", sizeof s_state->fx_cur);
    s_state->fx_rate = rate;
    strlcpy_safe(s_state->fx_date, fx_date, sizeof s_state->fx_date);
    s_state->fee = fee;
    xSemaphoreGive(s_mtx);
}

/* ---------- Liquid sources: started here, run by lsync.c, collected by drain_liquid() ---------- */
static void liquid_status(int k, src_status_t when_data, src_status_t without, const char *err, uint8_t why)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    src_state_t *st = &s_state->src[k];
    st->status = st->have_data ? when_data : without;
    strlcpy_safe(st->error, err, sizeof st->error);
    st->why = why;
    xSemaphoreGive(s_mtx);
    ui_request();
}

static void start_liquid(const config_t *c, int k)
{
    src_rt_t *rt = &s_rt[k];
    if (!c->liquid_url[0]) {
        // nothing to ask: say where the node goes, and wait for it to be set (the settings change wakes us)
        liquid_status(k, SS_STALE, SS_UNSUPPORTED, LIQUID_NEEDS_NODE, WHY_LQ_NOT_SET);
        rt->need_scan = false;
        rt->retry_at = 0;
        rt->result = RES_FAIL;                // a result: it cannot be checked until the node is set
        return;
    }
    if (lsync_busy()) return;                 // another Liquid wallet is being checked; its result wakes us
    const source_cfg_t *s = config_source(c, rt->id);
    if (!s || !lsync_start(rt->id, rt->key, s->text, c)) return;
    rt->lq_busy = true;
    rt->need_scan = false;
    rt->retry_at = 0;
    rt->lq_started = now_ms();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_state->src[k].status = SS_SYNCING;
    xSemaphoreGive(s_mtx);
    ui_request();
}

static void drain_liquid(void)
{
    while (lsync_take(s_lqres)) {
        lsync_result_t *r = s_lqres;
        int k = slot_of(r->id);
        if (k < 0 || s_rt[k].key != r->key) continue;      // removed or re-pasted while it ran
        src_rt_t *rt = &s_rt[k];
        rt->lq_busy = false;
        if (!r->cancelled) rt->result = r->ok ? RES_OK : RES_FAIL;
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        src_state_t *st = &s_state->src[k];
        if (!r->cancelled) s_cycle.fresh |= 1u << k;
        if (r->cancelled) {
            st->status = st->have_data ? (st->error[0] ? SS_STALE : SS_OK) : SS_WAITING;
            rt->need_scan = true;
        } else if (r->ok) {
            st->confirmed = r->confirmed;
            st->pending = 0;                                  // this flow cannot see the mempool
            st->coins_confirmed = r->lbtc_coins;
            st->coins_pending = 0;
            st->checked = st->used = 0;
            st->tip = r->height;
            memcpy(st->coins, r->coins, sizeof r->coins[0] * r->ncoins);
            st->ncoins = r->ncoins;
            if (r->next_addr[0]) { strlcpy_safe(st->next_addr, r->next_addr, sizeof st->next_addr); st->next_idx = r->next_idx; }
            st->lq_end[0] = r->end[0];
            st->lq_end[1] = r->end[1];
            st->lq_unspents = r->unspents;
            st->lq_other = r->other_assets;
            st->lq_unreadable = r->unreadable;
            st->lq_fetched = r->fetched;
            st->have_data = true;
            st->last_good = time(NULL);
            st->status = r->incomplete ? SS_INCOMPLETE : SS_OK;
            strlcpy_safe(st->error, r->incomplete ? r->error : "", sizeof st->error);
            st->why = r->incomplete ? r->why : WHY_NONE;
            st->sync_permille = st->sync_block = -1;
            rt->retry_at = r->incomplete ? now_ms() + LIQUID_RETRY_MS : 0;
            rt->need_scan = r->widened;                       // the window grew: look again with it
        } else {
            st->status = st->have_data ? SS_STALE : SS_FAILED;
            strlcpy_safe(st->error, r->error, sizeof st->error);
            st->why = r->why;
            st->sync_permille = (int16_t)r->sync_permille;
            st->sync_block = r->sync_block;
            rt->retry_at = now_ms() + LIQUID_RETRY_MS;
        }
        xSemaphoreGive(s_mtx);
        ui_request();
    }
}

static void liquid_done(void) { if (s_task) xTaskNotify(s_task, BIT_LIQUID, eSetBits); }

// What this boot has checked, for the power task: worked out from the sync task's own slots at the end of a
// pass, and handed over under the lock. Until the first pass has prepared every source, nothing is known.
static void publish_cycle(void)
{
    sync_cycle_t y = { .known = s_reconciled, .connected = s_seen_online, .price_tried = s_price_tried };
    for (int k = 0; k < MAX_SOURCES; k++) {
        const src_rt_t *rt = &s_rt[k];
        if (!rt->id || !rt->usable) continue;
        y.usable++;
        if (rt->result == RES_OK) y.ok++;
        else if (rt->result == RES_FAIL) y.failed++;
        else y.unchecked++;
        if (rt->result != RES_NONE) y.fresh |= 1u << k;
        if (rt->lq_busy || rt->need_scan) y.running++;
    }
    // done: every source that can be checked has a result from this boot (worked or not), none is still
    // being checked or due, and the price was asked for. With no source to check at all, done once that is known.
    y.done = y.known && (y.usable == 0 || (y.connected && y.unchecked == 0 && y.running == 0 && y.price_tried));
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_cycle = y;
    xSemaphoreGive(s_mtx);
}

static uint32_t step(bool full);

uint32_t sync_step(bool full)
{
    if (s_demo) return 1000;
    uint32_t wait = step(full);
    publish_cycle();
    return wait;
}

static uint32_t step(bool full)
{
    if (s_reset) {
        // back from demo mode: read every source again
        s_reset = false;
        for (int k = 0; k < MAX_SOURCES; k++) forget_slot(k);
        s_scan_key = s_price_key = s_liquid_key = 0;
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        memset(s_state, 0, sizeof *s_state);
        s_state->status = ST_STARTING;
        xSemaphoreGive(s_mtx);
        full = true;
    }
    config_t *c = s_cfg;
    config_snapshot(c);
    reconcile(c);
    drain_liquid();
    int64_t now = now_ms();
    if (full || now >= s_next_full) {
        for (int k = 0; k < MAX_SOURCES; k++) {
            if (!s_rt[k].usable) continue;
            // a scheduled Liquid scan waits at least LIQUID_MIN_MS since the last one (Refresh now does not)
            if (s_rt[k].kind == SRC_LIQUID && !full && s_rt[k].lq_started && now - s_rt[k].lq_started < LIQUID_MIN_MS) continue;
            s_rt[k].need_scan = true;
        }
        s_price_due = true;
        s_last_full = now;
        s_next_full = now + (int64_t)c->refresh_seconds * 1000;
    }
    bool any = false;
    for (int k = 0; k < MAX_SOURCES; k++) any |= s_rt[k].usable;
    if (!any) { update_overall(c, NET_UP); return 3600 * 1000; }

    net_info_t n;
    net_get_info(&n);
    if (!n.connected) { update_overall(c, n.joining ? NET_JOINING : NET_DOWN); return n.joining ? 1000 : OFFLINE_WAIT_MS; }
    s_seen_online = true;
    update_overall(c, NET_UP);       // Wi-Fi is up: "refreshing" from now, not what the last pass said without it

    // Liquid first: those scans run in the background while the Bitcoin sources are checked below
    for (int i = 0; i < c->nsources; i++) {
        int k = slot_of(c->sources[i].id);
        if (k < 0 || !s_rt[k].usable || s_rt[k].kind != SRC_LIQUID || s_rt[k].lq_busy) continue;
        if (s_rt[k].need_scan || (s_rt[k].retry_at && now_ms() >= s_rt[k].retry_at)) start_liquid(c, k);
    }
    char down_net[12] = "", down_err[160] = "";
    bool scanned = false;
    for (int i = 0; i < c->nsources; i++) {
        int k = slot_of(c->sources[i].id);
        if (k < 0 || !s_rt[k].usable || s_rt[k].kind == SRC_LIQUID) continue;
        if (!s_rt[k].need_scan && !(s_rt[k].retry_at && now_ms() >= s_rt[k].retry_at)) continue;
        scan_rc_t rc = run_scan(c, k, down_net, down_err, sizeof down_err);
        if (rc == SCAN_ABORT) {
            pb_log("sync: settings changed, starting again");
            update_overall(c, NET_UP);
            return 0;
        }
        scanned = true;
    }
    if (scanned || s_price_due) fetch_price(c, down_net);
    drain_liquid();
    update_overall(c, NET_UP);

    now = now_ms();
    int64_t next = s_next_full;
    for (int k = 0; k < MAX_SOURCES; k++) {
        if (!s_rt[k].usable) continue;
        // a Liquid source waiting for the scan slot is started when the running scan's result wakes us
        bool waits = s_rt[k].kind == SRC_LIQUID && (s_rt[k].lq_busy || lsync_busy());
        if (s_rt[k].need_scan && !waits) next = now;
        if (s_rt[k].retry_at && s_rt[k].retry_at < next) next = s_rt[k].retry_at;
    }
    int64_t wait = next - now;
    return wait < 0 ? 0 : wait > 24 * 3600 * 1000LL ? 24 * 3600 * 1000 : (uint32_t)wait;
}

static void sync_task(void *arg)
{
    bool full = true;
    for (;;) {
        uint32_t wait = sync_step(full);
        uint32_t bits = 0;
        xTaskNotifyWait(0, UINT32_MAX, &bits, wait / portTICK_PERIOD_MS);   // not pdMS_TO_TICKS: long waits would overflow it
        full = (bits & BIT_FULL) != 0;
    }
}

bool sync_demo_active(void) { return s_demo; }

void sync_demo(bool on)
{
    static const struct { int64_t conf, pend; int cc, cp, checked, used; } SAMPLE[MAX_SOURCES] = {
        { 2797113, 50000, 6, 1, 49, 8 }, { 1250000, 0, 3, 0, 1, 1 }, { 480000, 0, 2, 0, 31, 4 },
        { 125000, 0, 1, 0, 1, 1 }, { 64000, 0, 1, 0, 22, 1 }, { 21000, 0, 1, 0, 1, 1 },
    };
    config_t *c = heap_caps_malloc(sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!c) return;
    config_snapshot(c);
    char fiat[4] = "USD";
    if (strcmp(c->fiat, "off") != 0) strlcpy_safe(fiat, c->fiat, sizeof fiat);
    s_demo = on;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    memset(s_state, 0, sizeof *s_state);
    if (on) {
        int n = c->nsources ? c->nsources : 1;
        s_state->demo = true;
        s_state->status = ST_OK;
        s_state->wallet_ok = true;
        s_state->have_data = true;
        s_state->tip = 976412;
        s_state->price = strcmp(fiat, "NZD") == 0 ? 170000 : 100000;   // sample prices
        s_state->price_usd = 100000;
        strcpy(s_state->price_cur, fiat);
        s_state->fee = 4;
        s_state->last_sync = time(NULL);
        for (int i = 0; i < n; i++) {
            src_state_t *r = &s_state->src[i];
            r->id = c->nsources ? c->sources[i].id : 1;
            r->key = c->nsources ? source_key(&c->sources[i]) : 0;
            r->kind = c->nsources ? source_kind_from_id(c->sources[i].kind) : SRC_BTC_DESC;
            r->status = SS_OK;
            r->have_data = true;
            r->last_good = s_state->last_sync;
            r->script = SCRIPT_WPKH;
            r->both_chains = true;
            r->confirmed = SAMPLE[i].conf;
            r->pending = SAMPLE[i].pend;
            r->coins_confirmed = SAMPLE[i].cc;
            r->coins_pending = SAMPLE[i].cp;
            r->checked = SAMPLE[i].checked;
            r->used = SAMPLE[i].used;
            r->tip = s_state->tip;
            r->next_idx = -1;
        }
        s_state->src[0].next_idx = 8;
        strcpy(s_state->src[0].next_addr, "bc1qexamp7eaddressf0rpr0t0typeqqqqqqqqqqqq");   // not a payable address
    } else {
        s_state->status = ST_STARTING;
        s_reset = true;      // the sync task reads every source again
    }
    xSemaphoreGive(s_mtx);
    free(c);
    ui_request();
    sync_request();
}

void sync_prepare(void)
{
    if (s_state) return;
    s_mtx = xSemaphoreCreateMutex();
    s_state = heap_caps_calloc(1, sizeof(app_state_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_cfg = heap_caps_calloc(1, sizeof(config_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_cfg_now = heap_caps_calloc(1, sizeof(config_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(s_state && s_cfg && s_cfg_now);
    s_state->status = ST_STARTING;
    s_lqres = heap_caps_calloc(1, sizeof *s_lqres, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(s_lqres);
}

void sync_init(void)
{
    sync_prepare();
    // checking starts now: whatever the remembered state said (even "no Wi-Fi" from a wake cut short) is not
    // shown as news before this start has tried. The first pass says how far it got.
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (s_state->wallet_ok || s_state->status == ST_STARTING) { s_state->status = ST_CONNECTING; s_state->error[0] = 0; }
    xSemaphoreGive(s_mtx);
    lsync_on_done(liquid_done);
    xTaskCreatePinnedToCore(sync_task, "sync", 16384, NULL, 4, &s_task, 1);
}

/* ---------- kept through deep sleep (0.5.0) ---------- */
// Before the last picture of a wake. A source still being checked, and (when this boot checked at all, so not
// on a face, low or empty run) a source with no result since boot, keeps its last numbers but shows as not
// updated: numbers remembered from before the sleep must not look freshly checked (0.5.1).
void sync_settle(app_state_t *s)
{
    sync_cycle_t cy;
    sync_cycle_info(&cy);
    net_info_t n;
    net_get_info(&n);
    bool checking = s_task != NULL && !s_demo;           // the sync task ran this boot (and the numbers are not the samples)
    bool cut = false;
    for (int k = 0; k < MAX_SOURCES; k++) {
        src_state_t *r = &s->src[k];
        if (!r->id || r->status == SS_INVALID || (r->status == SS_UNSUPPORTED && !r->have_data)) continue;
        bool running = r->status == SS_SYNCING || r->status == SS_WAITING;
        bool unchecked = checking && !(cy.fresh & (1u << k));
        if (!running && !unchecked) continue;
        cut = true;
        if (r->status == SS_STALE || r->status == SS_FAILED) continue;   // already shows its last problem
        r->status = r->have_data ? SS_STALE : SS_FAILED;
        strcpy(r->error, !n.connected ? "Not checked: Wi-Fi was not connected before the device went back to sleep"
                                      : "Not checked before the device went back to sleep");
    }
    if (cut) {
        bool unsettled = s->status == ST_OK || ST_IS_TRYING(s->status) || s->status == ST_WAITING;
        if (!n.connected && s->status != ST_NOWALLET) {
            s->status = ST_OFFLINE;                      // the panel: "NO WI-FI", and the time of the last good numbers
            strcpy(s->error, "Wi-Fi is not connected");
        } else if (unsettled) {
            s->status = s->have_data ? ST_PARTIAL : ST_OFFLINE;   // "<WALLET> NOT UPDATED", "LAST 16:45"
            strcpy(s->error, "Not every wallet was checked before the device went back to sleep");
        }
    } else if (ST_IS_TRYING(s->status)) {
        // caught between a source's result and the overall status: work it out from the sources
        bool down = false;
        for (int k = 0; k < MAX_SOURCES; k++) down |= s->src[k].id && (s->src[k].status == SS_STALE || s->src[k].status == SS_FAILED);
        s->status = down ? (s->have_data ? ST_PARTIAL : ST_OFFLINE) : (s->have_data ? ST_OK : ST_STARTING);
    }
    if (s->status == ST_CONNECTING || s->status == ST_REFRESHING) s->status = s->have_data ? ST_PARTIAL : ST_OFFLINE;   // never kept
    s->syncing_id = s->progress = s->progress_of = 0;
}

void sync_snapshot(sync_snap_t *out)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    sync_snapshot_of(s_state, out);
    xSemaphoreGive(s_mtx);
}

void sync_snapshot_of(const app_state_t *s, sync_snap_t *out)
{
    memset(out, 0, sizeof *out);
    // a "trying" state is about this start only: never kept through a sleep (sync_settle() has already settled it)
    out->status = s->status == ST_CONNECTING || s->status == ST_REFRESHING || s->status == ST_SYNCING ? (s->have_data ? ST_PARTIAL : ST_OFFLINE)
                : s->status;
    out->have_data = s->have_data;
    out->wallet_ok = s->wallet_ok;
    out->tip = s->tip;
    out->fee = s->fee;
    out->last_sync = (uint32_t)s->last_sync;
    out->price = s->price;
    out->price_usd = s->price_usd;
    out->fx_rate = s->fx_rate;
    strlcpy_safe(out->price_cur, s->price_cur, sizeof out->price_cur);
    strlcpy_safe(out->fx_cur, s->fx_cur, sizeof out->fx_cur);
    strlcpy_safe(out->fx_date, s->fx_date, sizeof out->fx_date);
    strlcpy_safe(out->error, s->error, sizeof out->error);
    for (int k = 0; k < MAX_SOURCES; k++) {
        const src_state_t *r = &s->src[k];
        sync_src_snap_t *o = &out->src[k];
        if (!r->id) continue;
        o->id = (int16_t)r->id;
        o->key = r->key;
        o->kind = (uint8_t)r->kind;
        // cut short by the sleep: the numbers are the last good ones
        src_status_t st = r->status;
        if (st == SS_SYNCING || st == SS_WAITING) st = r->have_data ? SS_STALE : SS_WAITING;
        o->status = (uint8_t)st;
        o->why = r->why;
        o->have_data = r->have_data;
        o->sync_permille = r->sync_permille;
        o->sync_block = r->sync_block;
        o->last_good = (uint32_t)r->last_good;
        o->confirmed = r->confirmed;
        o->pending = r->pending;
        o->coins_confirmed = r->coins_confirmed;
        o->coins_pending = r->coins_pending;
        o->checked = r->checked;
        o->used = r->used;
        o->tip = r->tip;
        o->next_idx = r->next_idx;
        strlcpy_safe(o->next_addr, r->next_addr, sizeof o->next_addr);
        strlcpy_safe(o->error, r->error, sizeof o->error);
        out->nsrc++;
    }
}

void sync_restore(const sync_snap_t *in)
{
    sync_prepare();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    app_state_t *s = s_state;
    s->status = (sync_status_t)in->status;
    s->have_data = in->have_data;
    s->wallet_ok = in->wallet_ok;
    s->tip = in->tip;
    s->fee = in->fee;
    s->last_sync = in->last_sync;
    s->price = in->price;
    s->price_usd = in->price_usd;
    s->fx_rate = in->fx_rate;
    strlcpy_safe(s->price_cur, in->price_cur, sizeof s->price_cur);
    strlcpy_safe(s->fx_cur, in->fx_cur, sizeof s->fx_cur);
    strlcpy_safe(s->fx_date, in->fx_date, sizeof s->fx_date);
    strlcpy_safe(s->error, in->error, sizeof s->error);
    s_restored = 0;
    for (int k = 0; k < MAX_SOURCES; k++) {
        const sync_src_snap_t *o = &in->src[k];
        src_state_t *r = &s->src[k];
        memset(r, 0, sizeof *r);
        if (!o->id) continue;
        r->id = o->id;
        r->key = o->key;
        r->kind = (source_kind_t)o->kind;
        r->status = (src_status_t)o->status;
        r->why = o->why;
        r->have_data = o->have_data;
        r->sync_permille = o->sync_permille;
        r->sync_block = o->sync_block;
        r->last_good = o->last_good;
        r->confirmed = o->confirmed;
        r->pending = o->pending;
        r->coins_confirmed = o->coins_confirmed;
        r->coins_pending = o->coins_pending;
        r->checked = o->checked;
        r->used = o->used;
        r->tip = o->tip;
        r->next_idx = o->next_idx;
        strlcpy_safe(r->next_addr, o->next_addr, sizeof r->next_addr);
        strlcpy_safe(r->error, o->error, sizeof r->error);
        s_restored |= 1u << k;
    }
    xSemaphoreGive(s_mtx);
}

void sync_cycle_info(sync_cycle_t *out)
{
    memset(out, 0, sizeof *out);
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    *out = s_cycle;
    xSemaphoreGive(s_mtx);
}

// Any task may ask. Reads only what the sync task handed over at the end of a pass (see publish_cycle), never
// its slots, which change under it in the middle of a pass.
bool sync_cycle_done(void)
{
    if (s_demo) return true;
    sync_cycle_t y;
    sync_cycle_info(&y);
    return y.done;
}

int sync_derive_count(void) { return s_derived; }
