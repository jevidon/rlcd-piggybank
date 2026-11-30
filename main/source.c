// Wallet sources: what a piece of pasted text is, and whether it can be used.
#include "source.h"
#include "btc.h"
#include "liquid.h"
#include "util.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_heap_caps.h"

static const char *KIND_IDS[SRC_KINDS] = { "btc-desc", "btc-addr", "liquid" };
static const char B58[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";

const char *source_kind_id(source_kind_t k) { return k > SRC_NONE && k < SRC_KINDS ? KIND_IDS[k] : ""; }

source_kind_t source_kind_from_id(const char *id)
{
    for (int k = 0; k < SRC_KINDS; k++)
        if (id && !strcmp(id, KIND_IDS[k])) return (source_kind_t)k;
    return SRC_NONE;
}

const char *source_default_label(source_kind_t k)
{
    switch (k) {
    case SRC_BTC_ADDR: return "Address";
    case SRC_LIQUID: return "Liquid";
    default: return "Wallet";
    }
}

static bool starts(const char *s, const char *pre) { return strncmp(s, pre, strlen(pre)) == 0; }
static bool starts_ci(const char *s, const char *pre) { return strncasecmp(s, pre, strlen(pre)) == 0; }

// Copies text without whitespace. Returns false when it does not fit.
static bool squeeze(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (const char *p = in ? in : ""; *p; p++) {
        if (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') continue;
        if (o + 1 >= n) { out[o] = 0; return false; }
        out[o++] = *p;
    }
    out[o] = 0;
    return true;
}

// "elwpkh(", "elsh(", "eltr(", ... : a lower-case word starting with "el", then a bracket.
static bool is_el_function(const char *s)
{
    if (!starts(s, "el")) return false;
    const char *p = s + 2;
    while (*p >= 'a' && *p <= 'z') p++;
    return p > s + 2 && *p == '(';
}

static bool has_private_key(const char *s)
{
    for (const char *p = s + (s[0] ? 1 : 0); *p; p++)
        if (strncasecmp(p, "prv", 3) == 0 && strchr("xtyzuvXTYZUV", p[-1])) return true;
    return false;
}

static bool all_b58(const char *s) { return *s && strspn(s, B58) == strlen(s); }

source_kind_t source_detect(const char *text, char *err, size_t errlen)
{
    char s[SOURCE_TEXT_MAX + 1];
    bool fits = squeeze(text, s, sizeof s);
    size_t n = strlen(s);
    if (!n) { snprintf(err, errlen, "Paste a wallet descriptor, an extended public key or a Bitcoin address."); return SRC_NONE; }
    if (has_private_key(s)) {
        snprintf(err, errlen, "This contains a private key. Paste the watch-only descriptor instead. The device never needs a private key and should never hold one.");
        return SRC_NONE;
    }
    if (all_b58(s) && (n == 51 || n == 52) && strchr("5KL9c", s[0])) {
        snprintf(err, errlen, "This looks like a private key. Paste an address or a watch-only descriptor instead. The device never needs a private key.");
        return SRC_NONE;
    }
    if (starts_ci(s, "lnbc") || starts_ci(s, "lntb") || starts_ci(s, "lnurl") || starts_ci(s, "lightning:")) {
        snprintf(err, errlen, "That is a Lightning invoice or link. Lightning balances are not supported yet.");
        return SRC_NONE;
    }
    if (starts(s, "ct(") || is_el_function(s)) return SRC_LIQUID;
    if (starts_ci(s, "lq1") || starts_ci(s, "ex1") || starts_ci(s, "tlq1") || starts_ci(s, "tex1") || starts_ci(s, "el1") || starts_ci(s, "ert1") ||
        (all_b58(s) && n >= 70 && (s[0] == 'V' || s[0] == 'C'))) {
        snprintf(err, errlen, "That is a Liquid address. Amounts on Liquid are hidden, so the device needs the wallet's ct(...) descriptor to read them. Paste that instead.");
        return SRC_NONE;
    }
    if (starts_ci(s, "bitcoin:") || starts_ci(s, "bc1") || starts_ci(s, "tb1") || starts_ci(s, "bcrt1") || starts(s, "addr(")) return SRC_BTC_ADDR;
    if (all_b58(s) && n >= 25 && n <= 35 && strchr("13mn2", s[0])) return SRC_BTC_ADDR;
    if (s[0] == '[' || (strchr("xyztuvYZUV", s[0]) && starts(s + 1, "pub"))) return SRC_BTC_DESC;
    const char *p = s;
    while (*p >= 'a' && *p <= 'z') p++;
    if (p > s && *p == '(') return SRC_BTC_DESC;
    if (!fits) { snprintf(err, errlen, "That is too long to be a wallet descriptor or an address."); return SRC_NONE; }
    snprintf(err, errlen, "This is not a wallet descriptor, extended public key or Bitcoin address that this device recognises.");
    return SRC_NONE;
}

static const char *script_words(script_t s)
{
    switch (s) {
    case SCRIPT_PKH: return "legacy";
    case SCRIPT_SH_WPKH: return "nested SegWit";
    case SCRIPT_WPKH: return "native SegWit";
    default: return "Taproot";
    }
}

static bool fail(source_info_t *o, const char *msg)
{
    o->ok = false;
    strlcpy_safe(o->error, msg, sizeof o->error);
    return false;
}

bool source_check(const char *text, const char *script_type, source_info_t *o)
{
    memset(o, 0, sizeof *o);
    o->kind = source_detect(text, o->error, sizeof o->error);
    if (o->kind == SRC_NONE) return false;
    if (!squeeze(text, o->text, sizeof o->text)) return fail(o, "That is too long. Check that only one wallet was pasted.");
    o->supported = true;
    switch (o->kind) {
    case SRC_BTC_DESC: {
        wallet_desc_t *w = heap_caps_malloc(sizeof *w, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!w) return fail(o, "Out of memory");
        desc_parse(o->text, script_type, w);
        o->testnet = w->testnet;
        if (w->ok) {
            snprintf(o->name, sizeof o->name, "Bitcoin %swallet, %s", w->testnet ? "testnet " : "", script_words(w->script));
            if (w->change_only) strlcpy_safe(o->note, "This descriptor covers change addresses only (/1/*). Use /<0;1>/* to watch the whole wallet.", sizeof o->note);
            o->ok = true;
        } else {
            strlcpy_safe(o->name, "Bitcoin wallet", sizeof o->name);
            fail(o, w->error);
        }
        free(w);
        return o->ok;
    }
    case SRC_BTC_ADDR: {
        strlcpy_safe(o->name, "Single Bitcoin address", sizeof o->name);
        char inner[SOURCE_TEXT_MAX + 1];
        strlcpy_safe(inner, o->text, sizeof inner);
        if (starts(inner, "addr(")) {
            // addr(ADDRESS)#checksum, the descriptor form of one address
            char *close = strchr(inner, ')');
            if (!close) return fail(o, "The brackets do not close properly. Part of it may have been cut off when copying.");
            *close = 0;
            memmove(inner, inner + 5, strlen(inner + 5) + 1);
        }
        btc_addr_t a;
        if (!addr_parse(inner, &a)) return fail(o, a.error);
        o->testnet = a.testnet;
        strlcpy_safe(o->text, a.addr, sizeof o->text);
        o->ok = true;
        return true;
    }
    case SRC_LIQUID: {
        // the Liquid core's own parser, so its specific reasons (eltr, multisig, no slip77 key...) reach the page
        strlcpy_safe(o->name, "Liquid wallet", sizeof o->name);
        liquid_desc_t *d = heap_caps_calloc(1, sizeof *d, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!d) return fail(o, "Out of memory");
        if (liquid_desc_parse(o->text, false, d)) { o->ok = true; o->testnet = d->testnet; }
        else fail(o, d->error);
        memset(d, 0, sizeof *d);            // the master blinding key
        free(d);
        return o->ok;
    }
    default:
        return false;
    }
}

uint32_t source_key(const source_cfg_t *s)
{
    uint32_t h = 2166136261u;
    const char *parts[3] = { s->kind, s->script_type, s->text };
    for (int i = 0; i < 3; i++) {
        for (const char *p = parts[i]; *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
        h ^= '|'; h *= 16777619u;
    }
    return h ? h : 1;
}
