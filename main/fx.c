// USD exchange rate for a currency mempool does not price (NZD). See fx.h.
#include "fx.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "nvs.h"
#include "cJSON.h"

#define TIMEOUT_S 15
#define EVERY_S   (24 * 3600)    // with a rate in hand: one fetch a day
#define RETRY_S   (10 * 60)      // after a failed fetch: wait at least this long
#define BODY_MAX  1024           // a real answer is about 70 bytes

// The last good rate, as kept in flash (namespace "pb", key "fx").
typedef struct {
    char cur[4];
    char date[12];
    char src[100];               // the source it came from
    double rate;
    int64_t at;                  // wall-clock time of the fetch, 0 when the clock was not set yet
} fx_saved_t;

static fx_saved_t s_fx;
static bool s_loaded;
static int64_t s_got_us = -1;    // esp_timer time of a good fetch during this boot, -1 = none
static int64_t s_tried_us = -1;  // esp_timer time of the last attempt, -1 = none
static char s_err[160];

typedef struct { char buf[BODY_MAX]; int len; bool overflow; } body_t;

const char *fx_last_error(void) { return s_err; }

static esp_err_t on_event(esp_http_client_event_t *e)
{
    body_t *b = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0) {
        if (b->len + e->data_len >= BODY_MAX) { b->overflow = true; return ESP_OK; }
        memcpy(b->buf + b->len, e->data, e->data_len);
        b->len += e->data_len;
        b->buf[b->len] = 0;
    }
    return ESP_OK;
}

static bool parse(const body_t *b, const char *currency, double *rate, char *date, size_t datelen, char *err, size_t errlen)
{
    cJSON *root = b->overflow ? NULL : cJSON_ParseWithLength(b->buf, b->len);
    const cJSON *base = cJSON_GetObjectItemCaseSensitive(root, "base");
    const cJSON *rates = cJSON_GetObjectItemCaseSensitive(root, "rates");
    const cJSON *r = cJSON_GetObjectItemCaseSensitive(rates, currency);
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(root, "date");
    bool ok = false;
    if (!cJSON_IsObject(rates)) snprintf(err, errlen, "The exchange-rate source answered, but not with exchange rates. Check the address.");
    else if (cJSON_IsString(base) && strcmp(base->valuestring, "USD") != 0) snprintf(err, errlen, "The exchange-rate source gave rates against %.8s instead of USD", base->valuestring);
    else if (!cJSON_IsNumber(r) || r->valuedouble <= 0) snprintf(err, errlen, "The exchange-rate source has no USD to %s rate", currency);
    else {
        *rate = r->valuedouble;
        strlcpy_safe(date, cJSON_IsString(d) ? d->valuestring : "", datelen);
        ok = true;
    }
    cJSON_Delete(root);
    return ok;
}

bool fx_fetch(const char *base_url, const char *currency, double *rate, char *date, size_t datelen, char *err, size_t errlen)
{
    char base[100];
    const char *s = base_url ? base_url : "";
    while (*s == ' ') s++;
    strlcpy_safe(base, s, sizeof base);
    for (int n = strlen(base); n > 0 && (base[n - 1] == ' ' || base[n - 1] == '/'); n--) base[n - 1] = 0;
    bool https = !strncmp(base, "https://", 8);
    if (!https && strncmp(base, "http://", 7) != 0) { snprintf(err, errlen, "The exchange-rate source must start with https:// or http://"); return false; }

    char url[160];
    snprintf(url, sizeof url, "%s/v1/latest?base=USD&symbols=%s", base, currency);
    body_t *b = calloc(1, sizeof *b);
    if (!b) { snprintf(err, errlen, "Out of memory"); return false; }
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = on_event,
        .user_data = b,
        .timeout_ms = TIMEOUT_S * 1000,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
        .disable_auto_redirect = true,
    };
    if (https) cfg.crt_bundle_attach = esp_crt_bundle_attach;
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) { free(b); snprintf(err, errlen, "Could not start a connection to the exchange-rate source"); return false; }
    esp_http_client_set_header(h, "Accept", "application/json");
    esp_err_t e = esp_http_client_perform(h);
    int st = e == ESP_OK ? esp_http_client_get_status_code(h) : -1;
    esp_http_client_cleanup(h);

    bool ok = false;
    if (e == ESP_ERR_HTTP_EAGAIN || e == ESP_ERR_HTTP_READ_TIMEOUT || e == ESP_ERR_TIMEOUT)
        snprintf(err, errlen, "The exchange-rate source took longer than %d seconds to answer.", TIMEOUT_S);
    else if (e == ESP_ERR_HTTP_CONNECT)
        snprintf(err, errlen, "Could not connect to the exchange-rate source. Check the address, and that the device can reach the internet.");
    else if (e != ESP_OK)
        snprintf(err, errlen, "Could not reach the exchange-rate source (%s)", esp_err_to_name(e));
    else if (st >= 300 && st < 400)
        snprintf(err, errlen, "The exchange-rate source redirects elsewhere (HTTP %d). Use the final address.", st);
    else if (st != 200)
        snprintf(err, errlen, "The exchange-rate source answered with HTTP %d", st);
    else
        ok = parse(b, currency, rate, date, datelen, err, errlen);
    free(b);
    return ok;
}

static void load(void)
{
    s_loaded = true;
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READONLY, &h) != ESP_OK) return;
    fx_saved_t v;
    size_t len = sizeof v;
    if (nvs_get_blob(h, "fx", &v, &len) == ESP_OK && len == sizeof v && v.rate > 0) {
        v.cur[sizeof v.cur - 1] = 0;
        v.date[sizeof v.date - 1] = 0;
        v.src[sizeof v.src - 1] = 0;
        s_fx = v;
    }
    nvs_close(h);
}

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "fx", &s_fx, sizeof s_fx) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

// Seconds since the kept rate was fetched, or -1 when that is not known (it came from flash and the clock
// was not set when it was fetched, or is not set now).
static int64_t age_s(void)
{
    if (s_got_us >= 0) return (esp_timer_get_time() - s_got_us) / 1000000;
    if (s_fx.at > 0 && time_is_valid()) {
        int64_t a = (int64_t)time(NULL) - s_fx.at;
        return a >= 0 ? a : -1;
    }
    return -1;
}

bool fx_usd_rate(const char *base_url, const char *currency, double *rate, char *date, size_t datelen)
{
    if (!s_loaded) load();
    bool have = s_fx.rate > 0 && !strcmp(s_fx.cur, currency);
    int64_t age = age_s();
    bool fresh = have && !strcmp(s_fx.src, base_url) && age >= 0 && age < EVERY_S;
    int64_t now = esp_timer_get_time();
    if (!fresh && (s_tried_us < 0 || now - s_tried_us >= RETRY_S * 1000000LL)) {
        s_tried_us = now;
        double r = 0;
        char d[sizeof s_fx.date] = "";
        if (fx_fetch(base_url, currency, &r, d, sizeof d, s_err, sizeof s_err)) {
            memset(&s_fx, 0, sizeof s_fx);
            strlcpy_safe(s_fx.cur, currency, sizeof s_fx.cur);
            strlcpy_safe(s_fx.date, d, sizeof s_fx.date);
            strlcpy_safe(s_fx.src, base_url, sizeof s_fx.src);
            s_fx.rate = r;
            s_fx.at = time_is_valid() ? (int64_t)time(NULL) : 0;
            s_got_us = now;
            s_err[0] = 0;
            save();
            have = true;
            pb_log("fx: 1 USD = %.4f %s (%s)", r, currency, d);
        } else if (have) {
            pb_log("fx: %s; keeping the rate%s%s", s_err, s_fx.date[0] ? " from " : "", s_fx.date);
        } else {
            pb_log("fx: %s", s_err);
        }
    }
    if (!have) return false;
    *rate = s_fx.rate;
    strlcpy_safe(date, s_fx.date, datelen);
    return true;
}
