// Dashboard web server: static page plus a small JSON API.
#include "web.h"
#include "config.h"
#include "sync.h"
#include "net.h"
#include "mempool.h"
#include "elements.h"
#include "liquid.h"
#include "fx.h"
#include "st7305.h"
#include "app.h"
#include "board.h"
#include "power.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha256.h"

extern const uint8_t index_start[] asm("_binary_index_html_start");
extern const uint8_t index_end[]   asm("_binary_index_html_end");
extern const uint8_t zones_start[] asm("_binary_zones_json_start");
extern const uint8_t zones_end[]   asm("_binary_zones_json_end");
extern const uint8_t bold_start[]  asm("_binary_bc_bold_ttf_start");
extern const uint8_t bold_end[]    asm("_binary_bc_bold_ttf_end");
extern const uint8_t semi_start[]  asm("_binary_bc_semi_ttf_start");
extern const uint8_t semi_end[]    asm("_binary_bc_semi_ttf_end");

// All handlers run on the single server task, so these scratch copies need no locking.
static config_t *s_c;
static app_state_t *s_s;

static bool authed_(httpd_req_t *req)
{
    config_snapshot(s_c);
    if (!s_c->pass_hash[0]) return true;
    char hdr[256];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof hdr) == ESP_OK && !strncmp(hdr, "Basic ", 6)) {
        unsigned char dec[192];
        size_t n = 0;
        if (mbedtls_base64_decode(dec, sizeof dec - 1, &n, (const unsigned char *)hdr + 6, strlen(hdr + 6)) == 0) {
            dec[n] = 0;
            const char *pass = strchr((char *)dec, ':');
            if (pass) {
                uint8_t h[32];
                char hex[65];
                mbedtls_sha256((const uint8_t *)pass + 1, strlen(pass + 1), h, 0);
                for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", h[i]);
                if (!strcmp(hex, s_c->pass_hash)) return true;
            }
        }
    }
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"Piggybank\"");
    httpd_resp_sendstr(req, "Password needed");
    return false;
}

// Every request that gets in counts as someone using the dashboard: while the device sleeps between
// refreshes on battery, it stays awake for five minutes after the last one. What the page asks for on its
// own timers (authed_poll: the state and the picture every 3 s, and the settings read back when the state
// says they changed, and the time zone list) does so only up to 15 minutes after the last
// deliberate act (authed_act: loading the page, saving, testing, refresh now, keep awake, Wi-Fi scan,
// restart, update), so a page left open does not keep the device awake for ever; on a refresh wake polls do
// not keep it awake at all, until a deliberate act (0.5.2, power_policy.h).
static bool authed_as(httpd_req_t *req, bool deliberate)
{
    if (!authed_(req)) return false;
    power_activity(deliberate);
    return true;
}
static bool authed_poll(httpd_req_t *req) { return authed_as(req, false); }
static bool authed_act(httpd_req_t *req) { return authed_as(req, true); }

static esp_err_t send_json(httpd_req_t *req, cJSON *root, const char *status)
{
    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (status) httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_sendstr(req, txt ? txt : "{}");
    free(txt);
    return e;
}

static esp_err_t send_ok(httpd_req_t *req)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    return send_json(req, r, NULL);
}

static esp_err_t send_err(httpd_req_t *req, const char *status, const char *msg)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", false);
    cJSON_AddStringToObject(r, "error", msg);
    return send_json(req, r, status);
}

// Reads the request body as text. Caller frees. NULL when missing or too large.
static char *read_body(httpd_req_t *req, size_t max)
{
    size_t len = req->content_len;
    if (!len || len > max) return NULL;
    char *buf = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, buf + got, len - got);
        if (r <= 0) { if (r == HTTPD_SOCK_ERR_TIMEOUT) continue; free(buf); return NULL; }
        got += r;
    }
    buf[len] = 0;
    return buf;
}

static cJSON *read_json(httpd_req_t *req, size_t max)
{
    char *b = read_body(req, max);
    if (!b) return NULL;
    cJSON *j = cJSON_Parse(b);
    free(b);
    return j;
}

static const char *jstr(const cJSON *o, const char *k, const char *def)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : def;
}

/* ---------- static files ---------- */
static esp_err_t h_index(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, (const char *)index_start, index_end - index_start);
}
static esp_err_t h_zones(httpd_req_t *req)
{
    if (!authed_poll(req)) return ESP_OK;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
    return httpd_resp_send(req, (const char *)zones_start, zones_end - zones_start);
}
static esp_err_t h_font(httpd_req_t *req)
{
    bool bold = strstr(req->uri, "bold") != NULL;
    httpd_resp_set_type(req, "font/ttf");
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=604800");
    return bold ? httpd_resp_send(req, (const char *)bold_start, bold_end - bold_start)
                : httpd_resp_send(req, (const char *)semi_start, semi_end - semi_start);
}
static esp_err_t h_screen(httpd_req_t *req)
{
    if (!authed_poll(req)) return ESP_OK;
    uint8_t *bmp = NULL;
    size_t n = st7305_bmp(&bmp);
    if (!n) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "image/bmp");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_send(req, (const char *)bmp, n);
    free(bmp);
    return e;
}

/* ---------- API ---------- */
static esp_err_t h_config_get(httpd_req_t *req)
{
    if (!authed_poll(req)) return ESP_OK;
    return send_json(req, config_to_json(), NULL);
}

static esp_err_t h_config_post(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    cJSON *j = read_json(req, 16 * 1024);
    if (!j) return send_err(req, "400 Bad Request", "The settings could not be read.");
    char err[200] = "";
    config_change_t ch;
    bool ok = config_apply_json(j, err, sizeof err, &ch);
    cJSON_Delete(j);
    if (!ok) {
        // 409: the request came from an out-of-date view of the wallet list; the page reloads the settings
        cJSON *r = cJSON_CreateObject();
        cJSON_AddBoolToObject(r, "ok", false);
        cJSON_AddStringToObject(r, "error", err);
        cJSON_AddBoolToObject(r, "stale", ch.conflict);
        cJSON_AddNumberToObject(r, "config_gen", config_generation());
        return send_json(req, r, ch.conflict ? "409 Conflict" : "400 Bad Request");
    }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddBoolToObject(r, "wifi_changed", ch.wifi);
    if (ch.added_id) cJSON_AddNumberToObject(r, "id", ch.added_id);
    cJSON_AddNumberToObject(r, "config_gen", config_generation());
    esp_err_t e = send_json(req, r, NULL);
    if (ch.net) net_apply_identity();
    if (ch.sync) sync_settings_changed();
    ui_request();
    if (ch.wifi) { vTaskDelay(pdMS_TO_TICKS(300)); net_apply_wifi(); }   // let the reply leave first
    return e;
}

static void add_coins_json(cJSON *arr, const src_state_t *r)
{
    for (int i = 0; i < r->ncoins; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "source", r->id);
        cJSON_AddNumberToObject(o, "chain", r->coins[i].chain);
        cJSON_AddNumberToObject(o, "idx", r->coins[i].idx);
        cJSON_AddStringToObject(o, "addr", r->coins[i].addr);
        cJSON_AddNumberToObject(o, "sats", (double)r->coins[i].sats);
        cJSON_AddNumberToObject(o, "height", r->coins[i].height);
        cJSON_AddItemToArray(arr, o);
    }
}

static esp_err_t h_state(httpd_req_t *req)
{
    if (!authed_poll(req)) return ESP_OK;      // also takes the settings snapshot in s_c
    sync_get(s_s);
    net_info_t n;
    net_get_info(&n);
    const app_state_t *s = s_s;
    const config_t *c = s_c;
    bool inc = c->include_unconfirmed;
    sync_totals_t t;
    sync_totals(c, s, &t);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "fw", FW_VERSION);
    cJSON_AddNumberToObject(r, "config_gen", config_generation());   // the page refetches settings when this changes
    const char *status = (n.setup_ap && !n.connected) ? "setup" : sync_status_name(s->status);
    cJSON_AddStringToObject(r, "status", status);
    cJSON_AddStringToObject(r, "error", s->error);
    cJSON_AddBoolToObject(r, "have_data", s->have_data);
    cJSON_AddBoolToObject(r, "wallet_ok", s->wallet_ok);
    cJSON *jn = cJSON_AddObjectToObject(r, "net");
    cJSON_AddBoolToObject(jn, "setup_ap", n.setup_ap);
    cJSON_AddStringToObject(jn, "ap_ssid", n.ap_ssid);
    cJSON_AddBoolToObject(jn, "connected", n.connected);
    cJSON_AddStringToObject(jn, "ssid", n.ssid);
    cJSON_AddStringToObject(jn, "ip", n.ip);
    cJSON_AddNumberToObject(jn, "rssi", n.rssi);
    cJSON_AddStringToObject(jn, "mac", n.mac);
    cJSON_AddStringToObject(jn, "hostname", n.hostname);
    // the totals, over the sources in the settings now
    int64_t total = t.confirmed + (inc ? t.pending : 0);
    int counted = t.coins_confirmed + (inc ? t.coins_pending : 0);
    cJSON *jb = cJSON_AddObjectToObject(r, "balance");
    cJSON_AddNumberToObject(jb, "confirmed", (double)t.confirmed);
    cJSON_AddNumberToObject(jb, "pending", (double)t.pending);
    cJSON_AddNumberToObject(jb, "total", (double)total);
    cJSON_AddNumberToObject(jb, "sources_counted", t.counted);
    cJSON_AddNumberToObject(jb, "sources_failing", t.failing);
    cJSON_AddNumberToObject(r, "coins_counted", counted < 0 ? 0 : counted);
    cJSON_AddNumberToObject(r, "checked", t.checked);
    cJSON_AddNumberToObject(r, "used", t.used);
    cJSON_AddNumberToObject(r, "syncing_source", s->syncing_id);
    cJSON_AddNumberToObject(r, "progress", s->progress);
    cJSON_AddNumberToObject(r, "progress_of", s->progress_of);
    cJSON_AddNumberToObject(r, "tip", s->tip);
    cJSON_AddNumberToObject(r, "price", s->price);
    cJSON_AddNumberToObject(r, "price_usd", s->price_usd);
    cJSON_AddStringToObject(r, "price_currency", s->price_cur);
    cJSON *jfx = cJSON_AddObjectToObject(r, "fx");
    cJSON_AddStringToObject(jfx, "currency", s->fx_cur);
    cJSON_AddNumberToObject(jfx, "rate", s->fx_rate);
    cJSON_AddStringToObject(jfx, "date", s->fx_date);
    cJSON_AddNumberToObject(r, "fee", s->fee);
    cJSON_AddNumberToObject(r, "last_sync", (double)s->last_sync);
    cJSON_AddNumberToObject(r, "now", (double)time(NULL));
    cJSON_AddBoolToObject(r, "time_valid", time_is_valid());
    int di = sync_deposit_source(c, s);
    const src_state_t *dep = di >= 0 ? sync_result(c, s, di) : NULL;
    cJSON_AddNumberToObject(r, "deposit_source", dep ? dep->id : 0);
    cJSON_AddStringToObject(r, "next_addr", dep ? dep->next_addr : "");
    cJSON_AddNumberToObject(r, "next_idx", dep ? dep->next_idx : -1);
    // each source, in the settings' order
    cJSON *js = cJSON_AddArrayToObject(r, "sources");
    cJSON *jc = cJSON_AddArrayToObject(r, "coins");
    for (int i = 0; i < c->nsources; i++) {
        const source_cfg_t *src = &c->sources[i];
        const src_state_t *x = sync_result(c, s, i);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", src->id);
        cJSON_AddStringToObject(o, "kind", src->kind);
        cJSON_AddStringToObject(o, "label", src->label);
        // no result yet for this text: the device is about to read it
        cJSON_AddStringToObject(o, "status", x ? sync_source_status_name(x->status) : "waiting");
        cJSON_AddStringToObject(o, "error", x ? x->error : "");
        // what kind of problem error describes; a Liquid node that is syncing also says how far it has got
        cJSON_AddStringToObject(o, "why", x ? sync_why_name(x->why) : "");
        if (x && x->why == WHY_LQ_SYNCING) {
            if (x->sync_permille >= 0) cJSON_AddNumberToObject(o, "sync_progress", x->sync_permille / 10.0);
            if (x->sync_block >= 0) cJSON_AddNumberToObject(o, "sync_block", x->sync_block);
        }
        cJSON_AddBoolToObject(o, "have_data", x && x->have_data);
        if (x && x->kind == SRC_LIQUID && x->status != SS_INVALID) {
            cJSON_AddStringToObject(o, "network", x->testnet ? "liquidtestnet" : "liquid");
            cJSON_AddBoolToObject(o, "both_chains", x->both_chains);
            cJSON *ja = cJSON_AddArrayToObject(o, "addresses");
            for (int a = 0; a < 3; a++) cJSON_AddItemToArray(ja, cJSON_CreateString(x->check_addr[a]));
            cJSON *lq = cJSON_AddObjectToObject(o, "liquid");
            cJSON *jw = cJSON_AddArrayToObject(lq, "window");
            cJSON_AddItemToArray(jw, cJSON_CreateNumber(x->lq_end[0]));
            cJSON_AddItemToArray(jw, cJSON_CreateNumber(x->lq_end[1]));
            cJSON_AddNumberToObject(lq, "unspents", x->lq_unspents);
            cJSON_AddNumberToObject(lq, "other_assets", x->lq_other);
            cJSON_AddNumberToObject(lq, "unreadable", x->lq_unreadable);
            cJSON_AddNumberToObject(lq, "fetched", x->lq_fetched);
        }
        if (x && (x->kind == SRC_BTC_DESC || x->kind == SRC_BTC_ADDR) && x->status != SS_INVALID) {
            cJSON_AddStringToObject(o, "network", x->testnet ? "testnet" : "mainnet");
            if (x->kind == SRC_BTC_DESC) {
                cJSON_AddStringToObject(o, "script", script_name(x->script));
                cJSON_AddBoolToObject(o, "both_chains", x->both_chains);
            }
            cJSON *ja = cJSON_AddArrayToObject(o, "addresses");
            for (int a = 0; a < 3; a++) cJSON_AddItemToArray(ja, cJSON_CreateString(x->check_addr[a]));
        }
        if (x && x->have_data) {
            int64_t tot = x->confirmed + (inc ? x->pending : 0);
            int cc = x->coins_confirmed + (inc ? x->coins_pending : 0);
            cJSON_AddNumberToObject(o, "confirmed", (double)x->confirmed);
            cJSON_AddNumberToObject(o, "pending", (double)x->pending);
            cJSON_AddNumberToObject(o, "total", (double)tot);
            cJSON_AddNumberToObject(o, "coins_counted", cc < 0 ? 0 : cc);
            cJSON_AddNumberToObject(o, "checked", x->checked);
            cJSON_AddNumberToObject(o, "used", x->used);
            cJSON_AddNumberToObject(o, "tip", x->tip);
            cJSON_AddNumberToObject(o, "last_good", (double)x->last_good);
            add_coins_json(jc, x);
        }
        if (x && x->next_addr[0]) {
            cJSON_AddStringToObject(o, "next_addr", x->next_addr);
            cJSON_AddNumberToObject(o, "next_idx", x->next_idx);
        }
        cJSON_AddItemToArray(js, o);
    }
    if (s->demo && !c->nsources) add_coins_json(jc, &s->src[0]);
    int mv = 0, pct = 0;
    battery_read(&mv, &pct);
    cJSON *jbat = cJSON_AddObjectToObject(r, "battery");
    cJSON_AddNumberToObject(jbat, "mv", mv);
    cJSON_AddNumberToObject(jbat, "pct", pct);
    cJSON_AddNumberToObject(r, "uptime", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(r, "heap", (double)heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
    power_state_json(r);
    cJSON *jl = cJSON_AddArrayToObject(r, "log");
    char line[128];
    for (int i = 0; pb_log_get(i, line, sizeof line); i++) cJSON_AddItemToArray(jl, cJSON_CreateString(line));
    return send_json(req, r, NULL);
}

static esp_err_t h_refresh(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    sync_request();
    return send_ok(req);
}

// Keep the dashboard open for a while longer when the device sleeps between refreshes. Body: {"minutes": 30}.
static esp_err_t h_awake(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    cJSON *j = read_json(req, 256);
    const cJSON *m = j ? cJSON_GetObjectItemCaseSensitive(j, "minutes") : NULL;
    int minutes = cJSON_IsNumber(m) ? m->valueint : 30;
    cJSON_Delete(j);
    power_keep_awake(minutes);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    power_state_json(r);
    return send_json(req, r, NULL);
}

// Says what pasted text is, and for a Bitcoin wallet the first addresses, to compare with the wallet itself.
// Body: {"text": "...", "script_type": "wpkh"}. "descriptor" is accepted in place of "text".
static esp_err_t h_check(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    cJSON *j = read_json(req, 4096);
    if (!j) return send_err(req, "400 Bad Request", "Nothing to check.");
    source_info_t *info = heap_caps_calloc(1, sizeof *info, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    wallet_desc_t *w = heap_caps_calloc(1, sizeof *w, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!info || !w) { free(info); free(w); cJSON_Delete(j); return send_err(req, "500 Internal Server Error", "Out of memory"); }
    const char *text = jstr(j, "text", jstr(j, "descriptor", ""));
    char script[10];
    strlcpy_safe(script, jstr(j, "script_type", "wpkh"), sizeof script);
    source_check(text, script, info);
    cJSON_Delete(j);
    bool scan_change = s_c->scan_change;
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", info->ok);
    cJSON_AddStringToObject(r, "kind", source_kind_id(info->kind));
    cJSON_AddStringToObject(r, "kind_name", info->name);
    cJSON_AddBoolToObject(r, "supported", info->ok && info->supported);
    cJSON_AddStringToObject(r, "error", info->ok ? "" : info->error);
    cJSON_AddStringToObject(r, "note", info->note);
    if (info->kind != SRC_LIQUID) cJSON_AddStringToObject(r, "network", info->testnet ? "testnet" : "mainnet");
    char a[3][112] = {"", "", ""};
    if (info->kind == SRC_BTC_DESC) {
        desc_parse(info->text, script, w);
        cJSON_AddStringToObject(r, "script", script_name(w->script));
        cJSON_AddBoolToObject(r, "both_chains", w->both_chains);
        cJSON_AddBoolToObject(r, "needs_script", w->needs_script);
        cJSON_AddStringToObject(r, "checksum", w->checksum);
        if (w->ok) {
            if (!w->change_only) { wallet_address(w, 0, 0, a[0], 72); wallet_address(w, 0, 1, a[1], 72); }
            if (w->both_chains || w->change_only || scan_change) wallet_address(w, 1, 0, a[2], 72);
        }
    } else if (info->kind == SRC_LIQUID && info->ok) {
        // the confidential addresses the owner's Liquid app shows (Bull Bitcoin: Receive)
        liquid_desc_t *d = heap_caps_calloc(1, sizeof *d, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        liquid_addr_t *la = heap_caps_calloc(1, sizeof *la, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (d && la && liquid_desc_parse(info->text, false, d)) {
            cJSON_AddStringToObject(r, "script", d->script == LIQUID_ELWPKH ? "wpkh" : "sh-wpkh");
            cJSON_AddBoolToObject(r, "both_chains", d->both_chains);
            cJSON_AddStringToObject(r, "checksum", d->checksum);
            cJSON_AddStringToObject(r, "network", d->testnet ? "liquidtestnet" : "liquid");
            if (!d->change_only) {
                if (liquid_address(d, 0, 0, la)) strlcpy_safe(a[0], la->confidential, sizeof a[0]);
                if (liquid_address(d, 0, 1, la)) strlcpy_safe(a[1], la->confidential, sizeof a[1]);
            }
            if ((d->both_chains || d->change_only || scan_change) && liquid_address(d, 1, 0, la)) strlcpy_safe(a[2], la->confidential, sizeof a[2]);
        }
        if (d) { memset(d, 0, sizeof *d); free(d); }
        if (la) { memset(la, 0, sizeof *la); free(la); }
        if (!s_c->liquid_url[0]) cJSON_AddStringToObject(r, "needs", LIQUID_NEEDS_NODE);
    } else if (info->kind == SRC_BTC_ADDR && info->ok) {
        btc_addr_t ad;
        addr_parse(info->text, &ad);
        cJSON_AddStringToObject(r, "address", ad.addr);
        cJSON_AddStringToObject(r, "addr_type", addr_type_name(ad.type));
    }
    cJSON *ja = cJSON_AddArrayToObject(r, "addresses");
    for (int i = 0; i < 3; i++) cJSON_AddItemToArray(ja, cJSON_CreateString(a[i]));
    free(w);
    free(info);
    return send_json(req, r, NULL);
}

static void add_step(cJSON *steps, bool ok, const char *text)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", ok);
    cJSON_AddStringToObject(o, "text", text);
    cJSON_AddItemToArray(steps, o);
}

static esp_err_t h_test(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    cJSON *j = read_json(req, 8192);
    if (!j) return send_err(req, "400 Bad Request", "Nothing to test.");
    sync_get(s_s);
    cJSON *r = cJSON_CreateObject(), *steps = cJSON_CreateArray();
    bool all = false;
    char err[160] = "", msg[260];
    // a Bitcoin source to try an address lookup with: the first one that has an address to look up
    const src_state_t *probe = NULL;
    for (int i = 0; i < s_c->nsources && !probe; i++) {
        const src_state_t *x = sync_result(s_c, s_s, i);
        if (x && (x->kind == SRC_BTC_DESC || x->kind == SRC_BTC_ADDR) && (x->check_addr[0][0] || x->check_addr[2][0])) probe = x;
    }
    const char *net = jstr(j, "network", "auto");
    if (!strcmp(net, "auto")) net = (probe && probe->testnet) ? "testnet4" : "mainnet";
    const char *fiat = jstr(j, "fiat", "off");
    bool nzd = !strcmp(fiat, "NZD");
    const char *fx_url = jstr(j, "fx_url", "");
    if (!fx_url[0]) fx_url = s_c->fx_url;
    net_info_t n;
    net_get_info(&n);
    mp_client_t *m = NULL;
    if (!n.connected) add_step(steps, false, "The device is not on your Wi-Fi yet, so it cannot reach the server.");
    else if (!(m = mp_open(jstr(j, "url", ""), net, jstr(j, "tls", "verify"), jstr(j, "ca_pem", ""), err, sizeof err))) add_step(steps, false, err);
    else {
        int tip = 0;
        if (!mp_tip_height(m, &tip)) add_step(steps, false, mp_last_error(m));
        else {
            char num[20];
            fmt_commas(tip, num, sizeof num);
            snprintf(msg, sizeof msg, "Reached the server. Latest block is %s.", num);
            add_step(steps, true, msg);
            const char *addr = !probe ? "" : probe->check_addr[0][0] ? probe->check_addr[0] : probe->check_addr[2];
            if (!addr[0]) {
                add_step(steps, true, "Save a wallet first to test address lookups as well.");
                all = true;
            } else {
                mp_addr_stats_t st;
                if (mp_address(m, addr, &st)) { add_step(steps, true, "Address lookups are switched on."); all = true; }
                else if (mp_last_status(m) >= 400) {
                    // the server answered and refused: that is what a mempool without an address backend does
                    snprintf(msg, sizeof msg, "%s. The server needs an Electrum or Esplora backend for address lookups.", mp_last_error(m));
                    add_step(steps, false, msg);
                } else add_step(steps, false, mp_last_error(m));
            }
            if (strcmp(fiat, "off") != 0) {
                // mempool has no NZD price: the device uses its USD price and an exchange rate
                const char *ask = nzd ? "USD" : fiat;
                double p = 0;
                if (mp_price(m, ask, &p)) {
                    char f[40];
                    fmt_fiat(p, ask, f, sizeof f);
                    snprintf(msg, sizeof msg, "Price available: 1 BTC = %s.", f);
                    add_step(steps, true, msg);
                } else add_step(steps, false, mp_last_error(m));
            }
        }
        mp_close(m);
    }
    if (n.connected && nzd) {
        // after closing the server connection, so two encrypted connections are not open at once
        double rate = 0;
        char date[16] = "";
        if (fx_fetch(fx_url, "NZD", &rate, date, sizeof date, err, sizeof err)) {
            snprintf(msg, sizeof msg, "Exchange rate available: 1 USD = %.4f NZD%s%s%s.", rate, date[0] ? " (" : "", date, date[0] ? ")" : "");
            add_step(steps, true, msg);
        } else add_step(steps, false, err);
    }
    cJSON_Delete(j);
    cJSON_AddBoolToObject(r, "ok", all);
    cJSON_AddItemToObject(r, "steps", steps);
    return send_json(req, r, NULL);
}

// Test connection for the Liquid node: what is in the form (the stored password when none is typed).
// Each step asks something the scan needs, so a missing rpcwhitelist entry shows up here.
static esp_err_t h_test_liquid(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    cJSON *j = read_json(req, 2048);
    if (!j) return send_err(req, "400 Bad Request", "Nothing to test.");
    cJSON *r = cJSON_CreateObject(), *steps = cJSON_CreateArray();
    char err[220], msg[260];
    bool all = false;
    const cJSON *pw = cJSON_GetObjectItemCaseSensitive(j, "rpc_pass");
    net_info_t n;
    net_get_info(&n);
    er_client_t *c = NULL;
    cJSON *res = NULL;
    er_status_t st;
    if (!n.connected) add_step(steps, false, "The device is not on your Wi-Fi yet, so it cannot reach the node.");
    else if (!(c = er_open(jstr(j, "url", ""), jstr(j, "rpc_user", ""), cJSON_IsString(pw) && pw->valuestring[0] ? pw->valuestring : s_c->liquid_pass, err, sizeof err)))
        add_step(steps, false, err);
    else if (!er_call(c, "getblockchaininfo", "[]", 30, false, &res, err, sizeof err, &st)) add_step(steps, false, err);
    else {
        const cJSON *chain = cJSON_GetObjectItemCaseSensitive(res, "chain"), *blocks = cJSON_GetObjectItemCaseSensitive(res, "blocks");
        char num[20];
        fmt_commas(cJSON_IsNumber(blocks) ? blocks->valueint : 0, num, sizeof num);
        snprintf(msg, sizeof msg, "Reached the node. Chain %s, block %s.", cJSON_IsString(chain) ? chain->valuestring : "unknown", num);
        add_step(steps, true, msg);
        bool good = true;
        if (cJSON_IsString(chain) && strcmp(chain->valuestring, "liquidv1") && strcmp(chain->valuestring, "liquidtestnet")) {
            add_step(steps, false, "That is not a Liquid node: the chain should be liquidv1 (or liquidtestnet).");
            good = false;
        }
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(res, "initialblockdownload"))) {
            char words[64];
            int pm, blk;
            er_sync_progress(res, &pm, &blk, words, sizeof words);
            snprintf(msg, sizeof msg, "The node is still catching up with the chain (%s). Balances show once it has.", words);
            add_step(steps, false, msg);
            good = false;
        }
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(res, "pruned"))) {
            add_step(steps, false, "The node is pruned. Coins older than its pruned blocks cannot be read; run it with prune=0.");
            good = false;
        }
        cJSON_Delete(res);
        res = NULL;
        // the other calls the scan makes; answers that are errors from the node itself still prove access
        if (!er_call(c, "scantxoutset", "[\"status\"]", 30, false, &res, err, sizeof err, &st)) { add_step(steps, false, err); good = false; }
        else add_step(steps, true, "Scanning for coins (scantxoutset) is allowed.");
        cJSON_Delete(res);
        res = NULL;
        char hash[65] = "";
        if (!er_call(c, "getblockhash", "[0]", 30, false, &res, err, sizeof err, &st) || !cJSON_IsString(res)) { add_step(steps, false, err); good = false; }
        else strlcpy_safe(hash, res->valuestring, sizeof hash);
        cJSON_Delete(res);
        res = NULL;
        if (hash[0]) {
            char p[160];
            const uint8_t *b;
            size_t bl;
            snprintf(p, sizeof p, "[\"%064d\",false,\"%s\"]", 0, hash);
            bool got = er_call_hex(c, "getrawtransaction", p, 30, 4096, &b, &bl, err, sizeof err, &st);
            if (got || st.code == -5) add_step(steps, true, "Reading transactions from blocks (getblockhash, getrawtransaction) is allowed.");
            else { add_step(steps, false, err); good = false; }
        }
        all = good;
    }
    er_close(c);
    cJSON_Delete(res);
    cJSON_Delete(j);
    cJSON_AddBoolToObject(r, "ok", all);
    cJSON_AddItemToObject(r, "steps", steps);
    return send_json(req, r, NULL);
}

static esp_err_t h_scan(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    cJSON *r = cJSON_CreateObject();
    net_scan(cJSON_AddArrayToObject(r, "networks"));
    return send_json(req, r, NULL);
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(900));
    esp_restart();
}

static esp_err_t h_restart(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return send_ok(req);
}

static esp_err_t h_reset(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    config_factory_reset();
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return send_ok(req);
}

static esp_err_t h_ota_(httpd_req_t *req);
static esp_err_t h_ota(httpd_req_t *req)
{
    power_busy(true);                               // never sleep in the middle of a firmware update
    esp_err_t e = h_ota_(req);
    power_busy(false);
    return e;
}

static esp_err_t h_ota_(httpd_req_t *req)
{
    if (!authed_act(req)) return ESP_OK;
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) return send_err(req, "500 Internal Server Error", "No space set aside for updates.");
    if (req->content_len < 100 * 1024 || req->content_len > part->size) return send_err(req, "400 Bad Request", "That does not look like a firmware file.");
    esp_ota_handle_t h;
    if (esp_ota_begin(part, OTA_SIZE_UNKNOWN, &h) != ESP_OK) return send_err(req, "500 Internal Server Error", "Could not start the update.");
    char *buf = malloc(4096);
    size_t left = req->content_len;
    bool ok = buf != NULL;
    while (ok && left) {
        int r = httpd_req_recv(req, buf, left < 4096 ? left : 4096);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0 || esp_ota_write(h, buf, r) != ESP_OK) ok = false;
        else left -= r;
    }
    free(buf);
    if (!ok) { esp_ota_abort(h); return send_err(req, "500 Internal Server Error", "The upload was interrupted."); }
    if (esp_ota_end(h) != ESP_OK) return send_err(req, "400 Bad Request", "The file is not valid firmware for this device.");
    if (esp_ota_set_boot_partition(part) != ESP_OK) return send_err(req, "500 Internal Server Error", "Could not switch to the new firmware.");
    pb_log("ota: new firmware written, restarting");
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
    return send_ok(req);
}

void web_start(void)
{
    s_c = heap_caps_calloc(1, sizeof *s_c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_s = heap_caps_calloc(1, sizeof *s_s, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 24;
    cfg.stack_size = 16384;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 15;
    cfg.send_wait_timeout = 15;
    httpd_handle_t srv = NULL;
    if (httpd_start(&srv, &cfg) != ESP_OK) { pb_log("web: server failed to start"); return; }
    const httpd_uri_t routes[] = {
        { "/", HTTP_GET, h_index, NULL },
        { "/zones.json", HTTP_GET, h_zones, NULL },
        { "/fonts/bc-bold.ttf", HTTP_GET, h_font, NULL },
        { "/fonts/bc-semi.ttf", HTTP_GET, h_font, NULL },
        { "/screen.bmp", HTTP_GET, h_screen, NULL },
        { "/api/config", HTTP_GET, h_config_get, NULL },
        { "/api/config", HTTP_POST, h_config_post, NULL },
        { "/api/state", HTTP_GET, h_state, NULL },
        { "/api/refresh", HTTP_POST, h_refresh, NULL },
        { "/api/awake", HTTP_POST, h_awake, NULL },
        { "/api/check", HTTP_POST, h_check, NULL },
        { "/api/test", HTTP_POST, h_test, NULL },
        { "/api/test-liquid", HTTP_POST, h_test_liquid, NULL },
        { "/api/wifi/scan", HTTP_GET, h_scan, NULL },
        { "/api/restart", HTTP_POST, h_restart, NULL },
        { "/api/factory-reset", HTTP_POST, h_reset, NULL },
        { "/api/ota", HTTP_POST, h_ota, NULL },
    };
    for (size_t i = 0; i < sizeof routes / sizeof routes[0]; i++) httpd_register_uri_handler(srv, &routes[i]);
}
