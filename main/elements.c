// Elements Core (Liquid) JSON-RPC client: POST / with basic auth, JSON-RPC 1.0 bodies.
// Every call is logged with its method, HTTP status, answer size and time, so a first run against a real
// node can be followed from the USB log. Credentials, parameters (they hold the wallet's xpub) and answers
// are never logged.
#include "elements.h"
#include "liquid.h"
#include "util.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"
#include "mdns.h"
#include "lwip/ip4_addr.h"

#define BODY_MAX_DEFAULT (512 * 1024)

struct er_client {
    char url[300];
    char host_hdr[110];        // original host[:port] when connecting by IP instead of a .local name
    char auth[240];            // "Basic ...", empty for none
    bool https, by_ip;
    esp_http_client_handle_t h;
    char *body;
    size_t len, cap, max;
    bool overflow;
    int seq;
    bool quiet;
    char terr[160];            // transport error of the last call
};

static esp_err_t on_event(esp_http_client_event_t *e)
{
    er_client_t *c = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0 && !c->overflow) {
        size_t need = c->len + (size_t)e->data_len + 1;
        if (need > c->max + 1) { c->overflow = true; return ESP_OK; }
        if (need > c->cap) {
            size_t ncap = c->cap ? c->cap * 2 : 8192;
            while (ncap < need) ncap *= 2;
            if (ncap > c->max + 1) ncap = c->max + 1;
            char *nb = heap_caps_realloc(c->body, ncap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nb) { c->overflow = true; return ESP_OK; }
            c->body = nb;
            c->cap = ncap;
        }
        memcpy(c->body + c->len, e->data, e->data_len);
        c->len += e->data_len;
        c->body[c->len] = 0;
    }
    return ESP_OK;
}

er_client_t *er_open(const char *url, const char *user, const char *pass, char *err, size_t errlen)
{
    char u[200];
    strlcpy_safe(u, url ? url : "", sizeof u);
    char *s = u;
    while (*s == ' ') s++;
    for (size_t n = strlen(s); n && (s[n - 1] == ' ' || s[n - 1] == '/'); n--) s[n - 1] = 0;
    const char *rest;
    bool https = false;
    if (!strncasecmp(s, "http://", 7)) rest = s + 7;
    else if (!strncasecmp(s, "https://", 8)) { rest = s + 8; https = true; }
    else { snprintf(err, errlen, *s ? "The Liquid node address must start with http://" : "No Liquid node has been set. Add it on the Mempool tab."); return NULL; }
    const char *slash = strchr(rest, '/');
    size_t hl = slash ? (size_t)(slash - rest) : strlen(rest);
    char hostport[110];
    if (!hl || hl >= sizeof hostport) { snprintf(err, errlen, "The Liquid node address has no server name in it"); return NULL; }
    memcpy(hostport, rest, hl);
    hostport[hl] = 0;
    er_client_t *c = heap_caps_calloc(1, sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!c) { snprintf(err, errlen, "Out of memory"); return NULL; }
    c->https = https;
    char host[100], target[110];
    strlcpy_safe(host, hostport, sizeof host);
    char *colon = strrchr(host, ':');
    const char *port = colon ? strrchr(hostport, ':') : "";
    if (colon) *colon = 0;
    strlcpy_safe(target, hostport, sizeof target);
    size_t hn = strlen(host);
    if (hn > 6 && !strcasecmp(host + hn - 6, ".local")) {
        // as in mempool.c: names ending in .local are found by multicast DNS
        char name[100];
        strlcpy_safe(name, host, sizeof name);
        name[hn - 6] = 0;
        esp_ip4_addr_t a = {0};
        if (mdns_query_a(name, 2500, &a) == ESP_OK && a.addr) {
            snprintf(target, sizeof target, IPSTR "%s", IP2STR(&a), port);
            strlcpy_safe(c->host_hdr, hostport, sizeof c->host_hdr);
            c->by_ip = true;
        }
    }
    snprintf(c->url, sizeof c->url, "%s://%s%s", https ? "https" : "http", target, slash ? slash : "/");
    if ((user && user[0]) || (pass && pass[0])) {
        char up[200];
        unsigned char b64[200];
        size_t n = 0;
        snprintf(up, sizeof up, "%s:%s", user ? user : "", pass ? pass : "");
        if (mbedtls_base64_encode(b64, sizeof b64 - 1, &n, (const unsigned char *)up, strlen(up)) == 0) {
            b64[n] = 0;
            snprintf(c->auth, sizeof c->auth, "Basic %s", (char *)b64);
        }
        memset(up, 0, sizeof up);
    }
    return c;
}

void er_close(er_client_t *c)
{
    if (!c) return;
    if (c->h) esp_http_client_cleanup(c->h);
    free(c->body);
    memset(c->auth, 0, sizeof c->auth);
    free(c);
}

static bool is_timeout(esp_err_t e) { return e == ESP_ERR_HTTP_EAGAIN || e == ESP_ERR_HTTP_READ_TIMEOUT || e == ESP_ERR_TIMEOUT; }

// Sends one request body. Returns the HTTP status, or -1 with c->terr set when there was no HTTP answer.
static int post(er_client_t *c, const char *body, int timeout_s)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        c->len = 0;
        c->overflow = false;
        if (c->body) c->body[0] = 0;
        bool reused = c->h != NULL;
        if (!c->h) {
            esp_http_client_config_t cfg = {
                .url = c->url,
                .method = HTTP_METHOD_POST,
                .event_handler = on_event,
                .user_data = c,
                .timeout_ms = timeout_s * 1000,
                .keep_alive_enable = true,
                .buffer_size = 2048,
                .buffer_size_tx = 1024,
                .disable_auto_redirect = true,
            };
            if (c->https) cfg.crt_bundle_attach = esp_crt_bundle_attach;
            c->h = esp_http_client_init(&cfg);
            if (!c->h) { snprintf(c->terr, sizeof c->terr, "Could not start a connection to the Liquid node"); return -1; }
        }
        esp_http_client_set_url(c->h, c->url);
        esp_http_client_set_method(c->h, HTTP_METHOD_POST);
        esp_http_client_set_timeout_ms(c->h, timeout_s * 1000);
        esp_http_client_set_header(c->h, "Content-Type", "application/json");
        if (c->auth[0]) esp_http_client_set_header(c->h, "Authorization", c->auth);
        if (c->by_ip) esp_http_client_set_header(c->h, "Host", c->host_hdr);
        esp_http_client_set_post_field(c->h, body, (int)strlen(body));
        esp_err_t e = esp_http_client_perform(c->h);
        if (e == ESP_OK) return esp_http_client_get_status_code(c->h);
        if (is_timeout(e)) snprintf(c->terr, sizeof c->terr, "The Liquid node did not answer within %d seconds.", timeout_s);
        else if (e == ESP_ERR_HTTP_CONNECT)
            snprintf(c->terr, sizeof c->terr, "Could not connect to the Liquid node. Check the address, and that the node accepts connections from the device (rpcbind, rpcallowip).");
        else snprintf(c->terr, sizeof c->terr, "Could not reach the Liquid node (%s)", esp_err_to_name(e));
        esp_http_client_cleanup(c->h);
        c->h = NULL;
        if (!reused || is_timeout(e) || e == ESP_ERR_HTTP_CONNECT) break;   // only a stale kept-alive connection is worth a retry
    }
    return -1;
}

// Numbers after "amount" and "value" keys, wrapped in quotes. Returns a new buffer (caller frees) or NULL.
static char *quote_amounts(const char *in, size_t len)
{
    size_t extra = 0;
    for (const char *p = in; (p = strstr(p, "\"amount\"")) || 0; p++) extra += 2;
    for (const char *p = in; (p = strstr(p, "\"value\"")) || 0; p++) extra += 2;
    char *out = heap_caps_malloc(len + extra + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < len;) {
        bool key = !strncmp(in + i, "\"amount\"", 8) || !strncmp(in + i, "\"value\"", 7);
        if (!key) { out[o++] = in[i++]; continue; }
        size_t kl = in[i + 1] == 'a' ? 8 : 7;
        memcpy(out + o, in + i, kl);
        o += kl;
        i += kl;
        while (i < len && (in[i] == ' ' || in[i] == ':')) out[o++] = in[i++];
        if (i < len && (in[i] == '-' || (in[i] >= '0' && in[i] <= '9'))) {
            out[o++] = '"';
            while (i < len && strchr("-+.eE0123456789", in[i])) out[o++] = in[i++];
            out[o++] = '"';
        }
    }
    out[o] = 0;
    return out;
}

static void describe_http(const char *method, int http, char *err, size_t errlen)
{
    if (http == 401) snprintf(err, errlen, "The Liquid node refused the username or password (HTTP 401). Check them on the Mempool tab.");
    else if (http == 403) snprintf(err, errlen, "The Liquid node does not allow %s for this user (HTTP 403). Add it to rpcwhitelist in elements.conf.", method);
    else if (http == 503) snprintf(err, errlen, "The Liquid node is too busy to answer (HTTP 503). It is tried again later.");
    else snprintf(err, errlen, "The Liquid node answered %s with HTTP %d and no JSON-RPC reply. Is this the node's RPC port (7041 for Liquid)?", method, http);
}

static int s_seq;

static int do_call(er_client_t *c, const char *method, const char *params, int timeout_s, size_t max, er_status_t *st, char *err, size_t errlen)
{
    memset(st, 0, sizeof *st);
    c->max = max;
    size_t bl = strlen(method) + strlen(params) + 80;
    char *body = heap_caps_malloc(bl, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) { snprintf(err, errlen, "Out of memory"); st->http = -1; return -1; }
    snprintf(body, bl, "{\"jsonrpc\":\"1.0\",\"id\":\"pb%d\",\"method\":\"%s\",\"params\":%s}", ++s_seq, method, params);
    int64_t t0 = esp_timer_get_time();
    int http = post(c, body, timeout_s);
    free(body);
    st->http = http;
    st->bytes = c->len;
    st->too_large = c->overflow;
    if (!c->quiet || http != 200)
        pb_log("liquid rpc: %s -> HTTP %d, %u bytes%s, %d ms", method, http, (unsigned)c->len, c->overflow ? " (too large, not read)" : "",
               (int)((esp_timer_get_time() - t0) / 1000));
    if (http < 0) strlcpy_safe(err, c->terr, errlen);
    else if (c->overflow) snprintf(err, errlen, "The Liquid node's answer to %s was over %u KB, too large for the device to read.", method, (unsigned)(max / 1024));
    return http;
}

// Fills err (and st->code) from a JSON-RPC reply that carries an error. True when it did.
static bool rpc_error(const cJSON *root, const char *method, er_status_t *st, char *err, size_t errlen)
{
    const cJSON *e = cJSON_GetObjectItemCaseSensitive(root, "error");
    if (!cJSON_IsObject(e)) return false;
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(e, "code");
    const cJSON *msg = cJSON_GetObjectItemCaseSensitive(e, "message");
    st->code = cJSON_IsNumber(code) ? code->valueint : 0;
    snprintf(err, errlen, "The Liquid node said: %s (%s, code %d)", cJSON_IsString(msg) ? msg->valuestring : "error", method, st->code);
    return true;
}

bool er_call(er_client_t *c, const char *method, const char *params, int timeout_s, bool amounts_as_text,
             cJSON **result, char *err, size_t errlen, er_status_t *st)
{
    *result = NULL;
    int http = do_call(c, method, params, timeout_s, BODY_MAX_DEFAULT, st, err, errlen);
    if (http < 0 || st->too_large) return false;
    char *text = c->body ? c->body : "";
    char *quoted = NULL;
    if (amounts_as_text && c->len) { quoted = quote_amounts(c->body, c->len); if (quoted) text = quoted; }
    cJSON *root = cJSON_Parse(text);
    free(quoted);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        if (http == 200 && c->len) snprintf(err, errlen, "The Liquid node's answer to %s was not JSON-RPC.", method);
        else describe_http(method, http, err, errlen);
        return false;
    }
    if (rpc_error(root, method, st, err, errlen)) { cJSON_Delete(root); return false; }
    if (http != 200) { describe_http(method, http, err, errlen); cJSON_Delete(root); return false; }
    *result = cJSON_DetachItemFromObjectCaseSensitive(root, "result");
    cJSON_Delete(root);
    if (!*result) { snprintf(err, errlen, "The Liquid node's answer to %s has no result.", method); return false; }
    return true;
}

bool er_call_hex(er_client_t *c, const char *method, const char *params, int timeout_s, size_t max_bytes,
                 const uint8_t **bytes, size_t *len, char *err, size_t errlen, er_status_t *st)
{
    *bytes = NULL;
    *len = 0;
    int http = do_call(c, method, params, timeout_s, max_bytes * 2 + 256, st, err, errlen);
    if (http < 0 || st->too_large) return false;
    // {"result":"<hex>","error":null,"id":"..."}: find the hex without building a copy of it
    char *r = c->body ? strstr(c->body, "\"result\"") : NULL;
    char *q = r ? r + 8 : NULL;
    while (q && (*q == ' ' || *q == ':')) q++;
    if (!q || *q != '"') {
        cJSON *root = c->body ? cJSON_Parse(c->body) : NULL;
        if (!(root && rpc_error(root, method, st, err, errlen))) {
            if (root && http == 200) snprintf(err, errlen, "The Liquid node's answer to %s has no transaction in it.", method);
            else describe_http(method, http, err, errlen);
        }
        cJSON_Delete(root);
        return false;
    }
    char *hex = q + 1, *end = strchr(hex, '"');
    if (!end) { snprintf(err, errlen, "The Liquid node's answer to %s was cut off.", method); return false; }
    size_t n = liquid_hex_decode(hex, (size_t)(end - hex), (uint8_t *)hex, (size_t)(end - hex));
    if (!n) { snprintf(err, errlen, "The Liquid node's answer to %s is not a transaction in hex.", method); return false; }
    *bytes = (const uint8_t *)hex;
    *len = n;
    return true;
}

void er_sync_progress(const cJSON *bci, int *permille, int *block, char *words, size_t n)
{
    const cJSON *vp = cJSON_GetObjectItemCaseSensitive(bci, "verificationprogress");
    const cJSON *b = cJSON_GetObjectItemCaseSensitive(bci, "blocks");
    *permille = (cJSON_IsNumber(vp) && vp->valuedouble >= 0 && vp->valuedouble <= 1) ? (int)(vp->valuedouble * 1000) : -1;
    if (*permille > 999) *permille = 999;               // still syncing, so never "100%"
    *block = cJSON_IsNumber(b) && b->valuedouble >= 0 ? b->valueint : -1;
    char num[20] = "";
    if (*block >= 0) fmt_commas(*block, num, sizeof num);
    if (*permille >= 0 && *block >= 0) snprintf(words, n, "%d.%d%% done, at block %s", *permille / 10, *permille % 10, num);
    else if (*permille >= 0) snprintf(words, n, "%d.%d%% done", *permille / 10, *permille % 10);
    else if (*block >= 0) snprintf(words, n, "at block %s", num);
    else snprintf(words, n, "progress not known");
}

void er_quiet(er_client_t *c, bool quiet) { if (c) c->quiet = quiet; }

bool er_sats(const cJSON *v, int64_t *sats)
{
    if (cJSON_IsNumber(v)) {
        if (v->valuedouble < 0 || v->valuedouble > 21e6) return false;
        *sats = (int64_t)llround(v->valuedouble * 1e8);
        return true;
    }
    if (!cJSON_IsString(v)) return false;
    const char *p = v->valuestring;
    int64_t whole = 0, frac = 0;
    int digits = 0, fd = 0;
    for (; *p >= '0' && *p <= '9'; p++) { whole = whole * 10 + (*p - '0'); if (++digits > 8) return false; }
    if (*p == '.') for (p++; *p >= '0' && *p <= '9'; p++) { if (fd < 8) { frac = frac * 10 + (*p - '0'); fd++; } else if (*p != '0') return false; }
    if (*p || !digits) return false;
    for (; fd < 8; fd++) frac *= 10;
    *sats = whole * 100000000LL + frac;
    return *sats <= 2100000000000000LL;
}
