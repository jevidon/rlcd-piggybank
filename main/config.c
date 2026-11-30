#include "config.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "mbedtls/sha256.h"

static const char *TAG = "config";
static config_t *s_cfg;
static SemaphoreHandle_t s_mtx;
static uint32_t s_gen = 1;

#define FX_URL_DEFAULT "https://api.frankfurter.dev"
#define STALE_PAGE "This page is out of date: the device now keeps a list of wallets. Reload the page to change them."

static void defaults(config_t *c)
{
    memset(c, 0, sizeof *c);
    c->next_source_id = 1;
    c->gap_limit = 20;
    c->scan_change = true;
    c->include_unconfirmed = true;
    c->goal_enabled = false;
    c->goal_sats = 1000000;
    strcpy(c->goal_label, "Goal");
    strcpy(c->network, "auto");
    strcpy(c->tls, "verify");
    c->refresh_seconds = 600;
    strcpy(c->fiat, "USD");
    strcpy(c->fx_url, FX_URL_DEFAULT);
    strcpy(c->face, "balance");
    strcpy(c->unit, "sats");
    c->show_header = true;
    c->show_footer = true;
    strcpy(c->key_action, "face");
    strcpy(c->price_show, "off");
    strcpy(c->price_in, "usd");
    strcpy(c->price_where, "footer");
    strcpy(c->battery, "icon");
    strcpy(c->name, "Piggybank");
    strcpy(c->hostname, "piggybank");
    c->timezone[0] = 0;          // empty: the dashboard suggests the browser's zone
    strcpy(c->tz_posix, "UTC0");
    strcpy(c->clock, "24");
    strcpy(c->ntp, "pool.ntp.org");
    strcpy(c->power, "usb");
    c->sleep = false;
    c->battery_minutes = 60;
}

static void js_str(const cJSON *o, const char *k, char *dst, size_t n)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (cJSON_IsString(v) && v->valuestring) strlcpy_safe(dst, v->valuestring, n);
}
static void js_bool(const cJSON *o, const char *k, bool *dst)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (cJSON_IsBool(v)) *dst = cJSON_IsTrue(v);
}
static bool js_num(const cJSON *o, const char *k, double *dst)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (cJSON_IsNumber(v)) { *dst = v->valuedouble; return true; }
    return false;
}
// Copies the value only if it is one of the allowed words. Returns false (with err) on an unknown word.
static bool js_enum(const cJSON *o, const char *k, char *dst, size_t n, const char *allowed, char *err, size_t errlen)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!v) return true;
    if (!cJSON_IsString(v)) { snprintf(err, errlen, "%s must be text", k); return false; }
    char needle[24];
    snprintf(needle, sizeof needle, "|%s|", v->valuestring);
    if (strlen(v->valuestring) > 12 || !strstr(allowed, needle)) { snprintf(err, errlen, "%s has an unknown value", k); return false; }
    strlcpy_safe(dst, v->valuestring, n);
    return true;
}

static void sha256_hex(const char *s, char out[65])
{
    uint8_t h[32];
    mbedtls_sha256((const uint8_t *)s, strlen(s), h, 0);
    for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", h[i]);
}

static void clean_hostname(char *h)
{
    char out[36];
    int o = 0;
    for (char *p = h; *p && o < 31; p++) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c += 32;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') out[o++] = c;
    }
    out[o] = 0;
    if (!o) strcpy(out, "piggybank");
    strcpy(h, out);
}

/* ---------- sources ---------- */
#define SCRIPTS "|wpkh|tr|sh-wpkh|pkh|"

// A label without leading or trailing spaces, cut at a character boundary.
static void copy_label(char *dst, const char *src, size_t n)
{
    while (*src == ' ') src++;
    size_t l = strlen(src);
    while (l && src[l - 1] == ' ') l--;
    if (l >= n) {
        l = n - 1;
        while (l > 0 && ((uint8_t)src[l] & 0xC0) == 0x80) l--;
    }
    memcpy(dst, src, l);
    dst[l] = 0;
}

const source_cfg_t *config_source(const config_t *c, int id)
{
    for (int i = 0; i < c->nsources; i++)
        if (c->sources[i].id == id) return &c->sources[i];
    return NULL;
}
static int source_index(const config_t *c, int id)
{
    for (int i = 0; i < c->nsources; i++)
        if (c->sources[i].id == id) return i;
    return -1;
}

// A source as kept in flash. Nothing is refused, so an upgrade or an older entry is never lost.
static void load_source(config_t *c, const cJSON *o)
{
    if (!cJSON_IsObject(o) || c->nsources >= MAX_SOURCES) return;
    source_cfg_t *s = &c->sources[c->nsources];
    memset(s, 0, sizeof *s);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(o, "id");
    s->id = cJSON_IsNumber(id) && id->valuedouble >= 1 && id->valuedouble < 1e9 ? (int)id->valuedouble : 0;
    if (!s->id || config_source(c, s->id)) s->id = 0;          // missing or repeated: numbered below
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(o, "text");
    strlcpy_safe(s->text, cJSON_IsString(t) ? t->valuestring : "", sizeof s->text);
    char kind[16] = "", err[8];
    js_str(o, "kind", kind, sizeof kind);
    source_kind_t k = source_kind_from_id(kind);
    if (k == SRC_NONE) k = source_detect(s->text, err, sizeof err);
    if (k == SRC_NONE) k = SRC_BTC_DESC;                        // what older firmware assumed for any text
    strcpy(s->kind, source_kind_id(k));
    js_str(o, "label", s->label, sizeof s->label);
    js_str(o, "script_type", s->script_type, sizeof s->script_type);
    char needle[16];
    snprintf(needle, sizeof needle, "|%s|", s->script_type);
    if (!s->script_type[0] || !strstr(SCRIPTS, needle)) strcpy(s->script_type, "wpkh");
    c->nsources++;
}

// Fills in label, text and address type from a request. Text is checked, and refused when it is not usable.
static bool request_source(source_cfg_t *s, const cJSON *o, bool adding, char *err, size_t errlen)
{
    if (!js_enum(o, "script_type", s->script_type, sizeof s->script_type, SCRIPTS, err, errlen)) return false;
    if (!s->script_type[0]) strcpy(s->script_type, "wpkh");
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(o, "text");
    if (t && !cJSON_IsString(t)) { snprintf(err, errlen, "text must be text"); return false; }
    if (adding && !t) { snprintf(err, errlen, "Paste a wallet descriptor, an extended public key or a Bitcoin address."); return false; }
    if (t) {
        source_info_t *info = heap_caps_malloc(sizeof *info, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!info) { snprintf(err, errlen, "Out of memory"); return false; }
        bool ok = source_check(t->valuestring, s->script_type, info);
        if (!ok) strlcpy_safe(err, info->error, errlen);
        else {
            strcpy(s->kind, source_kind_id(info->kind));
            strlcpy_safe(s->text, info->text, sizeof s->text);
        }
        free(info);
        if (!ok) return false;
    }
    const cJSON *l = cJSON_GetObjectItemCaseSensitive(o, "label");
    if (l && !cJSON_IsString(l)) { snprintf(err, errlen, "label must be text"); return false; }
    if (l) copy_label(s->label, l->valuestring, sizeof s->label);
    if (!s->label[0]) strlcpy_safe(s->label, source_default_label(source_kind_from_id(s->kind)), sizeof s->label);
    return true;
}

static bool conflict(config_change_t *ch, char *err, size_t errlen, const char *msg)
{
    if (ch) ch->conflict = true;
    strlcpy_safe(err, msg, errlen);
    return false;
}

static int id_of(const cJSON *v)
{
    if (cJSON_IsObject(v)) v = cJSON_GetObjectItemCaseSensitive(v, "id");
    return cJSON_IsNumber(v) && v->valuedouble >= 1 && v->valuedouble < 1e9 ? (int)v->valuedouble : 0;
}

// The four ways a request can change the list. Each names sources by id, so a page that loaded before
// another change cannot undo that change.
static bool apply_source_ops(config_t *c, const cJSON *root, char *err, size_t errlen, config_change_t *ch)
{
    const cJSON *up = cJSON_GetObjectItemCaseSensitive(root, "source_update");
    const cJSON *rm = cJSON_GetObjectItemCaseSensitive(root, "source_remove");
    const cJSON *add = cJSON_GetObjectItemCaseSensitive(root, "source_add");
    const cJSON *ord = cJSON_GetObjectItemCaseSensitive(root, "source_order");
    if (up) {
        int i = source_index(c, id_of(up));
        if (!cJSON_IsObject(up) || !id_of(up)) { snprintf(err, errlen, "source_update needs the id of a wallet"); return false; }
        if (i < 0) return conflict(ch, err, errlen, "That wallet is no longer on the device. It may have been removed on another page.");
        if (!request_source(&c->sources[i], up, false, err, errlen)) return false;
    }
    if (rm) {
        int id = id_of(rm);
        if (!id) { snprintf(err, errlen, "source_remove needs the id of a wallet"); return false; }
        int i = source_index(c, id);
        if (i >= 0) {                                       // already gone is fine: the wish is met
            memmove(&c->sources[i], &c->sources[i + 1], sizeof c->sources[0] * (c->nsources - i - 1));
            c->nsources--;
            memset(&c->sources[c->nsources], 0, sizeof c->sources[0]);
        }
    }
    if (add) {
        if (!cJSON_IsObject(add)) { snprintf(err, errlen, "source_add must be an object"); return false; }
        if (c->nsources >= MAX_SOURCES) { snprintf(err, errlen, "There are already %d wallets, the most this device adds up. Remove one first.", MAX_SOURCES); return false; }
        source_cfg_t *s = &c->sources[c->nsources];
        memset(s, 0, sizeof *s);
        if (!request_source(s, add, true, err, errlen)) { memset(s, 0, sizeof *s); return false; }
        s->id = c->next_source_id++;
        c->nsources++;
        if (ch) ch->added_id = s->id;
    }
    if (ord) {
        int n = cJSON_GetArraySize(ord), ids[MAX_SOURCES];
        bool same = cJSON_IsArray(ord) && n == c->nsources;
        for (int i = 0; same && i < n; i++) {
            ids[i] = id_of(cJSON_GetArrayItem(ord, i));
            if (source_index(c, ids[i]) < 0) same = false;
            for (int j = 0; same && j < i; j++) if (ids[j] == ids[i]) same = false;
        }
        if (!same) return conflict(ch, err, errlen, "The wallet list changed on another page. The list has been reloaded; try again.");
        source_cfg_t *tmp = heap_caps_malloc(sizeof c->sources, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!tmp) { snprintf(err, errlen, "Out of memory"); return false; }
        for (int i = 0; i < n; i++) tmp[i] = c->sources[source_index(c, ids[i])];
        memcpy(c->sources, tmp, sizeof c->sources[0] * n);
        free(tmp);
    }
    return true;
}

// Applies JSON onto c. "stored" means the document came from flash and may carry secrets.
static bool apply(config_t *c, const cJSON *root, bool stored, char *err, size_t errlen, config_change_t *ch)
{
    const cJSON *w = cJSON_GetObjectItemCaseSensitive(root, "wallet");
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "mempool");
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(root, "display");
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "device");
    const cJSON *srcs = cJSON_GetObjectItemCaseSensitive(root, "sources");
    const cJSON *lq = cJSON_GetObjectItemCaseSensitive(root, "liquid");
    double n;
    if (stored) {
        if (srcs) {
            c->nsources = 0;
            const cJSON *o;
            cJSON_ArrayForEach(o, srcs) load_source(c, o);
        } else if (cJSON_IsObject(w)) {
            // Settings saved by firmware before the list: one wallet in the wallet section.
            const cJSON *ds = cJSON_GetObjectItemCaseSensitive(w, "descriptor");
            source_cfg_t *s = &c->sources[0];
            memset(s, 0, sizeof *s);
            if (cJSON_IsString(ds)) {
                size_t o = 0;
                for (const char *p = ds->valuestring; *p && o + 1 < sizeof s->text; p++)
                    if (*p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') s->text[o++] = *p;
                s->text[o] = 0;
            }
            if (s->text[0]) {
                cJSON *one = cJSON_CreateObject();
                cJSON_AddStringToObject(one, "text", s->text);
                const cJSON *lb = cJSON_GetObjectItemCaseSensitive(w, "label");
                cJSON_AddStringToObject(one, "label", cJSON_IsString(lb) ? lb->valuestring : "Savings");
                const cJSON *st = cJSON_GetObjectItemCaseSensitive(w, "script_type");
                if (cJSON_IsString(st)) cJSON_AddStringToObject(one, "script_type", st->valuestring);
                c->nsources = 0;
                load_source(c, one);
                cJSON_Delete(one);
                ESP_LOGI(TAG, "settings from older firmware: the wallet becomes source 1");
            }
        }
        if (js_num(root, "next_source_id", &n) && n >= 1 && n < 1e9) c->next_source_id = (int)n;
        // number any source that came without a usable id, then make sure no id is handed out twice
        for (int i = 0; i < c->nsources; i++) if (c->sources[i].id >= c->next_source_id) c->next_source_id = c->sources[i].id + 1;
        for (int i = 0; i < c->nsources; i++) if (!c->sources[i].id) c->sources[i].id = c->next_source_id++;
        if (c->next_source_id < 1) c->next_source_id = 1;
    } else {
        if (srcs) return conflict(ch, err, errlen, "Wallets are changed one at a time (source_add, source_update, source_remove, source_order), so that an out-of-date page cannot overwrite the list.");
        if (cJSON_IsObject(w) && (cJSON_GetObjectItemCaseSensitive(w, "descriptor") || cJSON_GetObjectItemCaseSensitive(w, "label") ||
                                  cJSON_GetObjectItemCaseSensitive(w, "script_type")))
            return conflict(ch, err, errlen, STALE_PAGE);
        if (!apply_source_ops(c, root, err, errlen, ch)) return false;
    }
    if (cJSON_IsObject(w)) {
        if (js_num(w, "gap_limit", &n)) c->gap_limit = n < 1 ? 1 : n > 100 ? 100 : (int)n;
        js_bool(w, "scan_change", &c->scan_change);
        js_bool(w, "include_unconfirmed", &c->include_unconfirmed);
        js_bool(w, "goal_enabled", &c->goal_enabled);
        if (js_num(w, "goal_sats", &n)) c->goal_sats = n < 0 ? 0 : (int64_t)n;
        js_str(w, "goal_label", c->goal_label, sizeof c->goal_label);
    }
    if (cJSON_IsObject(m)) {
        js_str(m, "url", c->url, sizeof c->url);
        if (!js_enum(m, "network", c->network, sizeof c->network, "|auto|mainnet|testnet4|signet|", err, errlen)) return false;
        if (!js_enum(m, "tls", c->tls, sizeof c->tls, "|verify|ca|skip|", err, errlen)) return false;
        const cJSON *ca = cJSON_GetObjectItemCaseSensitive(m, "ca_pem");
        if (cJSON_IsString(ca)) {
            if (strlen(ca->valuestring) >= sizeof c->ca_pem) { snprintf(err, errlen, "The CA certificate is too large (4 KB at most)"); return false; }
            strcpy(c->ca_pem, ca->valuestring);
        }
        if (js_num(m, "refresh_seconds", &n)) c->refresh_seconds = n < 60 ? 60 : n > 999 * 3600 ? 999 * 3600 : (int)n;
        if (!js_enum(m, "fiat", c->fiat, sizeof c->fiat, "|off|USD|EUR|GBP|CAD|CHF|AUD|NZD|JPY|", err, errlen)) return false;
        const cJSON *fx = cJSON_GetObjectItemCaseSensitive(m, "fx_url");
        if (cJSON_IsString(fx)) {
            const char *s = fx->valuestring;
            while (*s == ' ') s++;
            size_t l = strlen(s);
            while (l && (s[l - 1] == ' ' || s[l - 1] == '/')) l--;
            if (!l) strcpy(c->fx_url, FX_URL_DEFAULT);   // cleared: back to the public default
            else if (l >= sizeof c->fx_url) { snprintf(err, errlen, "The exchange-rate source address is too long"); return false; }
            else if (strncmp(s, "https://", 8) != 0 && strncmp(s, "http://", 7) != 0) { snprintf(err, errlen, "The exchange-rate source must start with https:// or http://"); return false; }
            else { memcpy(c->fx_url, s, l); c->fx_url[l] = 0; }
        }
    }
    if (cJSON_IsObject(lq)) {
        const cJSON *u = cJSON_GetObjectItemCaseSensitive(lq, "url");
        if (cJSON_IsString(u)) {
            const char *p = u->valuestring;
            while (*p == ' ') p++;
            size_t l = strlen(p);
            while (l && (p[l - 1] == ' ' || p[l - 1] == '/')) l--;
            if (l >= sizeof c->liquid_url) { snprintf(err, errlen, "The Liquid node address is too long"); return false; }
            if (l && strncmp(p, "http://", 7) != 0 && strncmp(p, "https://", 8) != 0) {
                snprintf(err, errlen, "The Liquid node address must start with http://, for example http://192.0.2.10:7041");
                return false;
            }
            memcpy(c->liquid_url, p, l);
            c->liquid_url[l] = 0;
        }
        js_str(lq, "rpc_user", c->liquid_user, sizeof c->liquid_user);
        const cJSON *pw = cJSON_GetObjectItemCaseSensitive(lq, "rpc_pass");
        if (cJSON_IsString(pw)) {
            if (strlen(pw->valuestring) >= sizeof c->liquid_pass) { snprintf(err, errlen, "The Liquid node password is too long (127 characters at most)"); return false; }
            strcpy(c->liquid_pass, pw->valuestring);
        }
    }
    if (cJSON_IsObject(d)) {
        if (!js_enum(d, "face", c->face, sizeof c->face, "|balance|goal|deposit|stats|price|", err, errlen)) return false;
        // stored settings keep a face older firmware does not know apart (see to_json)
        if (stored && !js_enum(d, "face_040", c->face, sizeof c->face, "|price|", err, errlen)) return false;
        if (!js_enum(d, "unit", c->unit, sizeof c->unit, "|sats|btc|USD|NZD|", err, errlen)) return false;
        // "orientation" (before 0.4.2: landscape or portrait) is ignored: the panel is landscape only
        js_bool(d, "flip", &c->flip);
        js_bool(d, "invert", &c->invert);
        js_bool(d, "show_header", &c->show_header);
        js_bool(d, "show_footer", &c->show_footer);
        js_bool(d, "privacy", &c->privacy);
        if (!js_enum(d, "key_action", c->key_action, sizeof c->key_action, "|face|privacy|refresh|", err, errlen)) return false;
        if (!js_enum(d, "price_show", c->price_show, sizeof c->price_show, "|off|price|sats|both|", err, errlen)) return false;
        if (!js_enum(d, "price_in", c->price_in, sizeof c->price_in, "|usd|same|", err, errlen)) return false;
        if (!js_enum(d, "price_where", c->price_where, sizeof c->price_where, "|footer|line|strip|header|", err, errlen)) return false;
        if (!js_enum(d, "battery", c->battery, sizeof c->battery, "|off|icon|percent|", err, errlen)) return false;
    }
    if (cJSON_IsObject(v)) {
        js_str(v, "name", c->name, sizeof c->name);
        if (!c->name[0]) strcpy(c->name, "Piggybank");
        js_str(v, "hostname", c->hostname, sizeof c->hostname);
        clean_hostname(c->hostname);
        js_str(v, "wifi_ssid", c->wifi_ssid, sizeof c->wifi_ssid);
        js_str(v, "timezone", c->timezone, sizeof c->timezone);
        js_str(v, "tz_posix", c->tz_posix, sizeof c->tz_posix);
        if (!c->tz_posix[0]) strcpy(c->tz_posix, "UTC0");
        if (!js_enum(v, "clock", c->clock, sizeof c->clock, "|24|12|", err, errlen)) return false;
        js_str(v, "ntp_server", c->ntp, sizeof c->ntp);
        if (!js_enum(v, "power", c->power, sizeof c->power, "|usb|battery|", err, errlen)) return false;
        js_bool(v, "sleep", &c->sleep);
        if (js_num(v, "battery_minutes", &n)) {
            int m = (int)n;
            if (n != m || (m != 15 && m != 30 && m != 60 && m != 120 && m != 240 && m != 720)) {
                snprintf(err, errlen, "The battery refresh interval is 15, 30, 60, 120, 240 or 720 minutes");
                return false;
            }
            c->battery_minutes = m;
        }
        if (stored) {
            js_str(v, "pass_hash", c->pass_hash, sizeof c->pass_hash);
            js_str(v, "wifi_pass", c->wifi_pass, sizeof c->wifi_pass);
        } else {
            const cJSON *p = cJSON_GetObjectItemCaseSensitive(v, "password");
            if (cJSON_IsString(p)) {
                if (p->valuestring[0]) sha256_hex(p->valuestring, c->pass_hash);
                else c->pass_hash[0] = 0;
            }
            const cJSON *wp = cJSON_GetObjectItemCaseSensitive(v, "wifi_password");
            if (cJSON_IsString(wp)) {
                size_t l = strlen(wp->valuestring);
                if (l && (l < 8 || l > 63)) { snprintf(err, errlen, "A Wi-Fi password is 8 to 63 characters long"); return false; }
                strlcpy_safe(c->wifi_pass, wp->valuestring, sizeof c->wifi_pass);
            }
        }
    }
    return true;
}

bool config_unit_is_fiat(const char *unit) { return !strcmp(unit, "USD") || !strcmp(unit, "NZD"); }

bool config_wants_price(const config_t *c)
{
    return strcmp(c->fiat, "off") != 0 || !strcmp(c->face, "price") || !strcmp(c->face, "balance") ||
           !strcmp(c->price_show, "price") || !strcmp(c->price_show, "sats") || !strcmp(c->price_show, "both");
}

// A fiat display unit needs the price in that same currency, so the two settings move together.
// root is the request (NULL when loading from flash, which only checks the rule still holds).
static void link_units(config_t *c, const cJSON *root)
{
    const cJSON *d = root ? cJSON_GetObjectItemCaseSensitive(root, "display") : NULL;
    const cJSON *m = root ? cJSON_GetObjectItemCaseSensitive(root, "mempool") : NULL;
    bool set_unit = cJSON_IsObject(d) && cJSON_GetObjectItemCaseSensitive(d, "unit");
    bool set_fiat = cJSON_IsObject(m) && cJSON_GetObjectItemCaseSensitive(m, "fiat");
    if (set_unit && config_unit_is_fiat(c->unit)) strcpy(c->fiat, c->unit);
    else if (set_fiat && config_unit_is_fiat(c->unit) && strcmp(c->fiat, c->unit) != 0) strcpy(c->unit, "sats");
    if (config_unit_is_fiat(c->unit) && strcmp(c->fiat, c->unit) != 0) strcpy(c->unit, "sats");
}

static cJSON *to_json(const config_t *c, bool stored)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *w = cJSON_AddObjectToObject(root, "wallet");
    cJSON_AddNumberToObject(w, "gap_limit", c->gap_limit);
    cJSON_AddBoolToObject(w, "scan_change", c->scan_change);
    cJSON_AddBoolToObject(w, "include_unconfirmed", c->include_unconfirmed);
    cJSON_AddBoolToObject(w, "goal_enabled", c->goal_enabled);
    cJSON_AddNumberToObject(w, "goal_sats", (double)c->goal_sats);
    cJSON_AddStringToObject(w, "goal_label", c->goal_label);
    if (stored) {
        // The first descriptor also goes where older firmware looks for it, so going back to an older
        // build still finds a wallet. This firmware reads only "sources" once it is there.
        const source_cfg_t *first = NULL;
        for (int i = 0; i < c->nsources && !first; i++) if (!strcmp(c->sources[i].kind, "btc-desc")) first = &c->sources[i];
        cJSON_AddStringToObject(w, "label", first ? first->label : "Savings");
        cJSON_AddStringToObject(w, "descriptor", first ? first->text : "");
        cJSON_AddStringToObject(w, "script_type", first ? first->script_type : "wpkh");
    }
    cJSON *ss = cJSON_AddArrayToObject(root, "sources");
    for (int i = 0; i < c->nsources; i++) {
        const source_cfg_t *s = &c->sources[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", s->id);
        cJSON_AddStringToObject(o, "kind", s->kind);
        cJSON_AddStringToObject(o, "label", s->label);
        cJSON_AddStringToObject(o, "text", s->text);
        cJSON_AddStringToObject(o, "script_type", s->script_type);
        cJSON_AddItemToArray(ss, o);
    }
    if (stored) cJSON_AddNumberToObject(root, "next_source_id", c->next_source_id);
    else {
        cJSON_AddNumberToObject(root, "max_sources", MAX_SOURCES);
        cJSON_AddNumberToObject(root, "config_gen", s_gen);
    }
    cJSON *m = cJSON_AddObjectToObject(root, "mempool");
    cJSON_AddStringToObject(m, "url", c->url);
    cJSON_AddStringToObject(m, "network", c->network);
    cJSON_AddStringToObject(m, "tls", c->tls);
    cJSON_AddStringToObject(m, "ca_pem", c->ca_pem);
    cJSON_AddNumberToObject(m, "refresh_seconds", c->refresh_seconds);
    cJSON_AddStringToObject(m, "fiat", c->fiat);
    cJSON_AddStringToObject(m, "fx_url", c->fx_url);
    cJSON *lq = cJSON_AddObjectToObject(root, "liquid");
    cJSON_AddStringToObject(lq, "url", c->liquid_url);
    cJSON_AddStringToObject(lq, "rpc_user", c->liquid_user);
    if (stored) cJSON_AddStringToObject(lq, "rpc_pass", c->liquid_pass);
    else cJSON_AddBoolToObject(lq, "has_rpc_pass", c->liquid_pass[0] != 0);
    cJSON *d = cJSON_AddObjectToObject(root, "display");
    // Firmware before 0.4.0 refuses a face it does not know, and then skips the rest of the stored settings
    // (Wi-Fi among them). So the stored face is one it knows, and the Price face is kept beside it.
    bool newer_face = stored && !strcmp(c->face, "price");
    cJSON_AddStringToObject(d, "face", newer_face ? "balance" : c->face);
    if (newer_face) cJSON_AddStringToObject(d, "face_040", c->face);
    cJSON_AddStringToObject(d, "unit", c->unit);
    cJSON_AddBoolToObject(d, "flip", c->flip);
    cJSON_AddBoolToObject(d, "invert", c->invert);
    cJSON_AddBoolToObject(d, "show_header", c->show_header);
    cJSON_AddBoolToObject(d, "show_footer", c->show_footer);
    cJSON_AddBoolToObject(d, "privacy", c->privacy);
    cJSON_AddStringToObject(d, "key_action", c->key_action);
    cJSON_AddStringToObject(d, "price_show", c->price_show);
    cJSON_AddStringToObject(d, "price_in", c->price_in);
    cJSON_AddStringToObject(d, "price_where", c->price_where);
    cJSON_AddStringToObject(d, "battery", c->battery);
    cJSON *v = cJSON_AddObjectToObject(root, "device");
    cJSON_AddStringToObject(v, "name", c->name);
    cJSON_AddStringToObject(v, "hostname", c->hostname);
    cJSON_AddStringToObject(v, "wifi_ssid", c->wifi_ssid);
    cJSON_AddStringToObject(v, "timezone", c->timezone);
    cJSON_AddStringToObject(v, "tz_posix", c->tz_posix);
    cJSON_AddStringToObject(v, "clock", c->clock);
    cJSON_AddStringToObject(v, "ntp_server", c->ntp);
    cJSON_AddStringToObject(v, "power", c->power);
    cJSON_AddBoolToObject(v, "sleep", c->sleep);
    cJSON_AddNumberToObject(v, "battery_minutes", c->battery_minutes);
    if (stored) {
        cJSON_AddStringToObject(v, "pass_hash", c->pass_hash);
        cJSON_AddStringToObject(v, "wifi_pass", c->wifi_pass);
    } else {
        cJSON_AddBoolToObject(v, "has_password", c->pass_hash[0] != 0);
        cJSON_AddBoolToObject(v, "has_wifi_password", c->wifi_pass[0] != 0);
    }
    return root;
}

static void save_locked(void)
{
    cJSON *root = to_json(s_cfg, true);
    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!txt) return;
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t e = nvs_set_blob(h, "cfg", txt, strlen(txt) + 1);
        if (e == ESP_OK) e = nvs_commit(h);
        if (e != ESP_OK) ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(e));
        nvs_close(h);
    }
    free(txt);
    s_gen++;
}

void config_init(void)
{
    if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
    if (!s_cfg) s_cfg = heap_caps_calloc(1, sizeof(config_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_cfg) s_cfg = calloc(1, sizeof(config_t));
    defaults(s_cfg);
    nvs_handle_t h;
    if (nvs_open("pb", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = 0;
    if (nvs_get_blob(h, "cfg", NULL, &len) == ESP_OK && len > 1) {
        char *txt = malloc(len);
        if (txt && nvs_get_blob(h, "cfg", txt, &len) == ESP_OK) {
            cJSON *root = cJSON_Parse(txt);
            char err[96];
            if (root && !apply(s_cfg, root, true, err, sizeof err, NULL)) ESP_LOGW(TAG, "stored settings: %s", err);
            link_units(s_cfg, NULL);
            cJSON_Delete(root);
        }
        free(txt);
    }
    nvs_close(h);
}

void config_snapshot(config_t *dst)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    memcpy(dst, s_cfg, sizeof *dst);
    xSemaphoreGive(s_mtx);
}

cJSON *config_to_json(void)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    cJSON *r = to_json(s_cfg, false);
    xSemaphoreGive(s_mtx);
    return r;
}

// True when the list differs in a way the sync cares about: which sources, and what each one scans.
static bool sources_differ(const config_t *a, const config_t *b)
{
    if (a->nsources != b->nsources) return true;
    for (int i = 0; i < a->nsources; i++) {
        const source_cfg_t *o = config_source(b, a->sources[i].id);
        if (!o || source_key(o) != source_key(&a->sources[i])) return true;
    }
    return false;
}

bool config_apply_json(const cJSON *root, char *err, size_t errlen, config_change_t *ch)
{
    if (ch) memset(ch, 0, sizeof *ch);
    config_t *next = heap_caps_malloc(sizeof(config_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!next) { snprintf(err, errlen, "Out of memory"); return false; }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    memcpy(next, s_cfg, sizeof *next);
    bool ok = apply(next, root, false, err, errlen, ch);
    if (ok) {
        link_units(next, root);
        if (ch) {
            ch->wifi = strcmp(next->wifi_ssid, s_cfg->wifi_ssid) || strcmp(next->wifi_pass, s_cfg->wifi_pass);
            ch->sync = sources_differ(next, s_cfg) ||
                next->gap_limit != s_cfg->gap_limit || next->scan_change != s_cfg->scan_change ||
                strcmp(next->url, s_cfg->url) || strcmp(next->network, s_cfg->network) || strcmp(next->tls, s_cfg->tls) ||
                strcmp(next->ca_pem, s_cfg->ca_pem) || strcmp(next->fiat, s_cfg->fiat) || strcmp(next->fx_url, s_cfg->fx_url) ||
                strcmp(next->liquid_url, s_cfg->liquid_url) || strcmp(next->liquid_user, s_cfg->liquid_user) ||
                strcmp(next->liquid_pass, s_cfg->liquid_pass) ||
                next->refresh_seconds != s_cfg->refresh_seconds ||
                config_wants_price(next) != config_wants_price(s_cfg);   // fiat off and a price display turned on: fetch it
            ch->net = strcmp(next->hostname, s_cfg->hostname) || strcmp(next->tz_posix, s_cfg->tz_posix) ||
                strcmp(next->ntp, s_cfg->ntp) || strcmp(next->name, s_cfg->name);
        }
        memcpy(s_cfg, next, sizeof *next);
        save_locked();
    }
    xSemaphoreGive(s_mtx);
    free(next);
    return ok;
}

void config_set_face(const char *face)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    strlcpy_safe(s_cfg->face, face, sizeof s_cfg->face);
    save_locked();
    xSemaphoreGive(s_mtx);
}

void config_set_privacy(bool on)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_cfg->privacy = on;
    save_locked();
    xSemaphoreGive(s_mtx);
}

void config_factory_reset(void)
{
    nvs_flash_erase();
}

uint32_t config_generation(void) { return s_gen; }
