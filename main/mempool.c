#include "mempool.h"
#include "util.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mdns.h"
#include "lwip/ip4_addr.h"

#define BODY_MAX (256 * 1024)
#define TIMEOUT_S 25       // Electrum-backed servers can take many seconds for an address with a long history

struct mp_client {
    char base[300];        // scheme://host[:port][/prefix][/network]/api
    char host_hdr[110];    // original host[:port] when we connect by IP instead of a .local name
    char cn[100];          // original host name, for certificate checks
    bool https, by_ip;
    char tls[8];
    char *ca;
    esp_http_client_handle_t h;
    char *body;
    int len, cap;
    bool overflow;
    int status;            // HTTP status of the last request, -1 when there was no HTTP answer
    char err[160];
};

const char *mp_last_error(mp_client_t *c) { return c->err; }
int mp_last_status(mp_client_t *c) { return c->status; }

static esp_err_t on_event(esp_http_client_event_t *e)
{
    mp_client_t *c = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0) {
        if (c->len + e->data_len + 1 > c->cap) {
            int ncap = c->cap ? c->cap * 2 : 4096;
            while (ncap < c->len + e->data_len + 1) ncap *= 2;
            if (ncap > BODY_MAX) { c->overflow = true; return ESP_OK; }
            char *nb = heap_caps_realloc(c->body, ncap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nb) { c->overflow = true; return ESP_OK; }
            c->body = nb; c->cap = ncap;
        }
        memcpy(c->body + c->len, e->data, e->data_len);
        c->len += e->data_len;
        c->body[c->len] = 0;
    }
    return ESP_OK;
}

mp_client_t *mp_open(const char *url, const char *network, const char *tls, const char *ca_pem, char *err, size_t errlen)
{
    char u[200];
    strlcpy_safe(u, url ? url : "", sizeof u);
    // trim spaces
    char *s = u;
    while (*s == ' ') s++;
    for (int n = strlen(s); n > 0 && (s[n - 1] == ' ' || s[n - 1] == '/'); n--) s[n - 1] = 0;
    bool https = false;
    const char *rest;
    if (!strncasecmp(s, "http://", 7)) rest = s + 7;
    else if (!strncasecmp(s, "https://", 8)) { rest = s + 8; https = true; }
    else { snprintf(err, errlen, *s ? "The mempool address must start with http:// or https://" : "No mempool address has been set"); return NULL; }

    char hostport[110], path[100] = "";
    const char *slash = strchr(rest, '/');
    size_t hl = slash ? (size_t)(slash - rest) : strlen(rest);
    if (!hl || hl >= sizeof hostport) { snprintf(err, errlen, "The mempool address has no server name in it"); return NULL; }
    memcpy(hostport, rest, hl); hostport[hl] = 0;
    if (slash) strlcpy_safe(path, slash, sizeof path);
    size_t pl = strlen(path);
    if (pl >= 4 && !strcasecmp(path + pl - 4, "/api")) path[pl - 4] = 0;

    char host[100];
    strlcpy_safe(host, hostport, sizeof host);
    char *colon = strrchr(host, ':');
    const char *port = "";
    if (colon) { *colon = 0; port = strrchr(hostport, ':'); }
    size_t hn = strlen(host);
    if (hn > 6 && !strcasecmp(host + hn - 6, ".onion")) { snprintf(err, errlen, "The device cannot reach Tor addresses. Use the server's address on your local network."); return NULL; }

    mp_client_t *c = heap_caps_calloc(1, sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!c) { snprintf(err, errlen, "Out of memory"); return NULL; }
    c->https = https;
    strlcpy_safe(c->tls, tls ? tls : "verify", sizeof c->tls);
    if (ca_pem && ca_pem[0]) c->ca = strdup(ca_pem);
    strlcpy_safe(c->cn, host, sizeof c->cn);

    char target[110];
    strlcpy_safe(target, hostport, sizeof target);
    if (hn > 6 && !strcasecmp(host + hn - 6, ".local")) {
        // Names ending in .local are found by multicast DNS. Look the address up ourselves and connect by IP.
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
    const char *net = (network && strcmp(network, "mainnet") != 0 && strcmp(network, "auto") != 0) ? network : "";
    snprintf(c->base, sizeof c->base, "%s://%s%s%s%s/api", https ? "https" : "http", target, path, *net ? "/" : "", net);
    return c;
}

void mp_close(mp_client_t *c)
{
    if (!c) return;
    if (c->h) esp_http_client_cleanup(c->h);
    free(c->body);
    free(c->ca);
    free(c);
}

static bool start_client(mp_client_t *c, const char *url)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = on_event,
        .user_data = c,
        .timeout_ms = TIMEOUT_S * 1000,
        .keep_alive_enable = true,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
        .disable_auto_redirect = true,
    };
    if (c->https) {
        if (!strcmp(c->tls, "ca") && c->ca) cfg.cert_pem = c->ca;
        else if (!strcmp(c->tls, "skip")) cfg.skip_cert_common_name_check = true;
        else cfg.crt_bundle_attach = esp_crt_bundle_attach;
        if (c->by_ip && strcmp(c->tls, "skip") != 0) cfg.common_name = c->cn;
    }
    c->h = esp_http_client_init(&cfg);
    return c->h != NULL;
}

static bool is_timeout(esp_err_t e) { return e == ESP_ERR_HTTP_EAGAIN || e == ESP_ERR_HTTP_READ_TIMEOUT || e == ESP_ERR_TIMEOUT; }

static void transport_error(mp_client_t *c, esp_err_t e)
{
    if (is_timeout(e)) snprintf(c->err, sizeof c->err, "The server took longer than %d seconds to answer.", TIMEOUT_S);
    else if (e == ESP_ERR_HTTP_CONNECT) snprintf(c->err, sizeof c->err, "Could not connect to the server. Check the address, and that the device's network can reach it.");
    else snprintf(c->err, sizeof c->err, "Could not reach the server (%s)", esp_err_to_name(e));
}

// Returns the HTTP status, or -1 when the server could not be reached. The body is in c->body.
static int http_get(mp_client_t *c, const char *path)
{
    char url[420];
    snprintf(url, sizeof url, "%s%s", c->base, path);
    c->status = -1;
    for (int attempt = 0; attempt < 2; attempt++) {
        c->len = 0; c->overflow = false;
        if (c->body) c->body[0] = 0;
        bool reused = c->h != NULL;   // the connection from the previous request may be kept alive
        if (!c->h) { if (!start_client(c, url)) { snprintf(c->err, sizeof c->err, "Could not start a connection to the server"); break; } }
        else esp_http_client_set_url(c->h, url);
        if (c->by_ip) esp_http_client_set_header(c->h, "Host", c->host_hdr);
        esp_http_client_set_header(c->h, "Accept", "application/json");
        esp_err_t e = esp_http_client_perform(c->h);
        if (e == ESP_OK) {
            int st = esp_http_client_get_status_code(c->h);
            c->status = st;
            if (c->overflow) { snprintf(c->err, sizeof c->err, "The server's answer was too large to handle"); return -1; }
            if (st >= 300 && st < 400) { snprintf(c->err, sizeof c->err, "The server redirects elsewhere (HTTP %d). Use the final address, for example https:// instead of http://", st); return st; }
            return st;
        }
        transport_error(c, e);
        esp_http_client_cleanup(c->h);
        c->h = NULL;
        // Only a kept-alive connection that went stale is worth one fresh try. A timeout or a failed
        // connect would just fail the same way again, after another wait.
        if (!reused || is_timeout(e) || e == ESP_ERR_HTTP_CONNECT) break;
    }
    return -1;
}

static void http_error(mp_client_t *c, int st, const char *what)
{
    if (st < 0 || (st >= 300 && st < 400)) return;   // message already set
    char snip[70] = "";
    if (c->body && c->len) {
        strlcpy_safe(snip, c->body, sizeof snip);
        for (char *p = snip; *p; p++) if (*p == '\n' || *p == '\r' || *p == '<') *p = ' ';
        for (int n = strlen(snip); n > 0 && snip[n - 1] == ' '; n--) snip[n - 1] = 0;
    }
    snprintf(c->err, sizeof c->err, "%s failed: HTTP %d%s%s", what, st, snip[0] ? " " : "", snip);
}

bool mp_tip_height(mp_client_t *c, int *height)
{
    int st = http_get(c, "/blocks/tip/height");
    if (st != 200 || !c->body) { http_error(c, st, "Asking for the latest block"); return false; }
    int h = atoi(c->body);
    if (h <= 0) { snprintf(c->err, sizeof c->err, "The server answered, but not like a mempool instance. Check the address."); return false; }
    *height = h;
    return true;
}

static double num(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

bool mp_address(mp_client_t *c, const char *addr, mp_addr_stats_t *out)
{
    char path[120];
    snprintf(path, sizeof path, "/address/%s", addr);
    int st = http_get(c, path);
    if (st != 200 || !c->body) { http_error(c, st, "Address lookup"); return false; }
    cJSON *root = cJSON_ParseWithLength(c->body, c->len);
    const cJSON *cs = cJSON_GetObjectItemCaseSensitive(root, "chain_stats");
    const cJSON *ms = cJSON_GetObjectItemCaseSensitive(root, "mempool_stats");
    if (!cJSON_IsObject(cs) || !cJSON_IsObject(ms)) {
        cJSON_Delete(root);
        snprintf(c->err, sizeof c->err, "Address lookup returned something unexpected. Is this a mempool instance with address lookups on?");
        return false;
    }
    memset(out, 0, sizeof *out);
    out->funded = (int64_t)num(cs, "funded_txo_sum");
    out->spent = (int64_t)num(cs, "spent_txo_sum");
    out->tx_count = (int)num(cs, "tx_count");
    out->utxo_count = (int)num(cs, "funded_txo_count") - (int)num(cs, "spent_txo_count");
    out->m_funded = (int64_t)num(ms, "funded_txo_sum");
    out->m_spent = (int64_t)num(ms, "spent_txo_sum");
    out->m_tx_count = (int)num(ms, "tx_count");
    out->m_utxo_delta = (int)num(ms, "funded_txo_count") - (int)num(ms, "spent_txo_count");
    cJSON_Delete(root);
    return true;
}

cJSON *mp_utxos(mp_client_t *c, const char *addr)
{
    char path[120];
    snprintf(path, sizeof path, "/address/%s/utxo", addr);
    int st = http_get(c, path);
    if (st != 200 || !c->body) { http_error(c, st, "Coin lookup"); return NULL; }
    cJSON *root = cJSON_ParseWithLength(c->body, c->len);
    if (!cJSON_IsArray(root)) { cJSON_Delete(root); return NULL; }
    return root;
}

bool mp_prices(mp_client_t *c, const char *currency, double *price, double *usd)
{
    *usd = 0;
    int st = http_get(c, "/v1/prices");
    if (st != 200 || !c->body) { http_error(c, st, "Price lookup"); return false; }
    cJSON *root = cJSON_ParseWithLength(c->body, c->len);
    double p = num(root, currency), u = num(root, "USD");
    cJSON_Delete(root);
    if (u > 0) *usd = u;
    if (p <= 0) { snprintf(c->err, sizeof c->err, "The server has no %s price right now", currency); return false; }
    *price = p;
    return true;
}

bool mp_price(mp_client_t *c, const char *currency, double *price)
{
    double usd;
    return mp_prices(c, currency, price, &usd);
}

bool mp_fee(mp_client_t *c, int *sat_per_vb)
{
    int st = http_get(c, "/v1/fees/recommended");
    if (st != 200 || !c->body) { http_error(c, st, "Fee lookup"); return false; }
    cJSON *root = cJSON_ParseWithLength(c->body, c->len);
    double f = num(root, "fastestFee");
    cJSON_Delete(root);
    if (f <= 0) return false;
    *sat_per_vb = (int)(f + 0.5);
    return true;
}
