// Liquid (Elements) watch-only maths: ct(slip77(...)) descriptors, confidential addresses, SLIP-77
// blinding keys, Elements transaction parsing and output unblinding (secp256k1-zkp range-proof rewind).
// Holds public keys and the master blinding key only. Nothing in here can sign or spend.
#include "liquid.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ripemd160.h"
#include "secp256k1.h"
#include "secp256k1_preallocated.h"
#include "secp256k1_ecdh.h"
#include "secp256k1_generator.h"
#include "secp256k1_rangeproof.h"

// Display byte order (as explorers and RPC print asset ids).
const uint8_t LIQUID_LBTC_ASSET[32] = {
    0x6f, 0x02, 0x79, 0xe9, 0xed, 0x04, 0x1c, 0x3d, 0x71, 0x0a, 0x9f, 0x57, 0xd0, 0xc0, 0x29, 0x28,
    0x41, 0x64, 0x60, 0xc4, 0xb7, 0x22, 0xae, 0x34, 0x57, 0xa1, 0x1e, 0xec, 0x38, 0x1c, 0x52, 0x6d };
const uint8_t LIQUID_TESTNET_LBTC_ASSET[32] = {
    0x14, 0x4c, 0x65, 0x43, 0x44, 0xaa, 0x71, 0x6d, 0x6f, 0x3a, 0xbc, 0xc1, 0xca, 0x90, 0xe5, 0x64,
    0x1e, 0x4e, 0x2a, 0x7f, 0x63, 0x3b, 0xc0, 0x9f, 0xe3, 0xba, 0xf6, 0x45, 0x85, 0x81, 0x9a, 0x49 };

#define MAX_MONEY 2100000000000000ULL   // 21 million L-BTC in sats, as in Elements

/* ---------- secp256k1 context ---------- */
// The context is small (a few hundred bytes); keep it in a static buffer so no heap is used.
static uint64_t s_ctx_mem[96];
static secp256k1_context *s_ctx;

static void secp_illegal(const char *msg, void *data)
{
    (void)data;
    pb_log("liquid: secp256k1 rejected a call: %s", msg);
}

void liquid_init(void)
{
    if (s_ctx) return;
    size_t need = secp256k1_context_preallocated_size(SECP256K1_CONTEXT_NONE);
    if (need > sizeof s_ctx_mem) {
        pb_log("liquid: secp256k1 context needs %u bytes, have %u", (unsigned)need, (unsigned)sizeof s_ctx_mem);
        return;
    }
    secp256k1_context *c = secp256k1_context_preallocated_create(s_ctx_mem, SECP256K1_CONTEXT_NONE);
    if (!c) return;
    // Without this an API misuse calls abort(). With it, the call just fails.
    secp256k1_context_set_illegal_callback(c, secp_illegal, NULL);
    s_ctx = c;
}

/* ---------- small helpers ---------- */
static void sha256(const uint8_t *d, size_t n, uint8_t out[32]) { mbedtls_sha256(d, n, out, 0); }

static void hash160(const uint8_t *d, size_t n, uint8_t out[20])
{
    uint8_t t[32];
    sha256(d, n, t);
    mbedtls_ripemd160(t, 32, out);
}

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) *v++ = 0;
}

static void reverse32(const uint8_t in[32], uint8_t out[32])
{
    for (int i = 0; i < 32; i++) out[i] = in[31 - i];
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

size_t liquid_hex_decode(const char *hex, size_t hex_len, uint8_t *out, size_t out_cap)
{
    if (!hex || !out || (hex_len & 1) || hex_len / 2 > out_cap) return 0;
    for (size_t i = 0; i < hex_len; i += 2) {
        int hi = hexval(hex[i]), lo = hexval(hex[i + 1]);
        if (hi < 0 || lo < 0) return 0;
        out[i / 2] = (uint8_t)(hi << 4 | lo);     // writes behind the read position, so in place is fine
    }
    return hex_len / 2;
}

void liquid_hex32(const uint8_t b[32], char out[65])
{
    static const char H[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { out[2 * i] = H[b[i] >> 4]; out[2 * i + 1] = H[b[i] & 15]; }
    out[64] = 0;
}

const char *liquid_strerror(liquid_err_t e)
{
    switch (e) {
    case LIQUID_OK: return "ok";
    case LIQUID_ERR_ARG: return "bad argument or not initialised";
    case LIQUID_ERR_TX: return "transaction data is malformed";
    case LIQUID_ERR_NO_OUTPUT: return "transaction has no output with that index";
    case LIQUID_ERR_NOT_OURS: return "range proof does not open with this blinding key";
    case LIQUID_ERR_BAD_PROOF: return "commitment or range proof is invalid";
    case LIQUID_ERR_UNSUPPORTED: return "output form not supported";
    }
    return "unknown error";
}

/* ---------- address encoding: bech32, blech32 and base58check ---------- */
static const char CS32[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
static const char B58[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";

// One step of the bech32 checksum (BIP-173), or of blech32 (Elements src/blech32.cpp, 12-char checksum).
static uint64_t polymod_step(uint64_t c, uint8_t v, bool blech)
{
    if (blech) {
        static const uint64_t G[5] = {0x7d52fba40bd886ULL, 0x5e8dbf1a03950cULL, 0x1c3a3c74072a18ULL, 0x385d72fa0e5139ULL, 0x7093e5a608865bULL};
        uint8_t top = (uint8_t)(c >> 55);
        c = ((c & 0x7fffffffffffffULL) << 5) ^ v;
        for (int i = 0; i < 5; i++) if ((top >> i) & 1) c ^= G[i];
    } else {
        static const uint32_t G[5] = {0x3b6a57b2UL, 0x26508e6dUL, 0x1ea119faUL, 0x3d4233ddUL, 0x2a1462b3UL};
        uint8_t top = (uint8_t)(c >> 25);
        c = ((c & 0x1ffffffULL) << 5) ^ v;
        for (int i = 0; i < 5; i++) if ((top >> i) & 1) c ^= G[i];
    }
    return c;
}

// Witness version 0 address: hrp + "1" + data + checksum. payload is the witness program, or for a
// confidential address the 33-byte blinding pubkey followed by the program. Both checksums use
// constant 1 for version 0.
static bool segwit_v0_encode(const char *hrp, bool blech, const uint8_t *payload, size_t plen, char *out, size_t outlen)
{
    uint8_t data[1 + 105];
    size_t n = 0;
    if (plen > 65) return false;      // 33-byte blinding key + a 32-byte program at most
    data[n++] = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < plen; i++) {
        acc = (acc << 8) | payload[i];
        bits += 8;
        while (bits >= 5) { bits -= 5; data[n++] = (acc >> bits) & 31; }
    }
    if (bits) data[n++] = (acc << (5 - bits)) & 31;

    size_t hl = strlen(hrp), cklen = blech ? 12 : 6;
    if (hl + 1 + n + cklen + 1 > outlen) return false;
    uint64_t c = 1;
    for (size_t i = 0; i < hl; i++) c = polymod_step(c, (uint8_t)hrp[i] >> 5, blech);
    c = polymod_step(c, 0, blech);
    for (size_t i = 0; i < hl; i++) c = polymod_step(c, (uint8_t)hrp[i] & 31, blech);
    for (size_t i = 0; i < n; i++) c = polymod_step(c, data[i], blech);
    for (size_t i = 0; i < cklen; i++) c = polymod_step(c, 0, blech);
    c ^= 1;
    size_t o = 0;
    memcpy(out, hrp, hl); o += hl;
    out[o++] = '1';
    for (size_t i = 0; i < n; i++) out[o++] = CS32[data[i]];
    for (size_t i = 0; i < cklen; i++) out[o++] = CS32[(c >> (5 * (cklen - 1 - i))) & 31];
    out[o] = 0;
    return true;
}

// Base58check of payload (any version bytes already at its start).
static bool b58check_encode(const uint8_t *payload, size_t n, char *out, size_t outlen)
{
    uint8_t buf[64], h[32];
    if (n + 4 > sizeof buf) return false;
    memcpy(buf, payload, n);
    sha256(payload, n, h);
    sha256(h, 32, h);
    memcpy(buf + n, h, 4);
    size_t total = n + 4, nd = 0;
    uint8_t digits[96];
    for (size_t i = 0; i < total; i++) {
        uint32_t carry = buf[i];
        for (size_t j = 0; j < nd; j++) {
            carry += (uint32_t)digits[j] << 8;
            digits[j] = carry % 58;
            carry /= 58;
        }
        while (carry) {
            if (nd >= sizeof digits) return false;
            digits[nd++] = carry % 58;
            carry /= 58;
        }
    }
    size_t zeros = 0;
    while (zeros < total && buf[zeros] == 0) zeros++;
    if (zeros + nd + 1 > outlen) return false;
    size_t o = 0;
    for (size_t i = 0; i < zeros; i++) out[o++] = '1';
    for (size_t j = nd; j > 0; j--) out[o++] = B58[digits[j - 1]];
    out[o] = 0;
    return true;
}

/* ---------- network parameters (Elements src/chainparams.cpp) ---------- */
typedef struct {
    const char *hrp, *blech_hrp;
    uint8_t p2sh, blinded;
} lnet_t;
static const lnet_t NET_MAIN = { "ex", "lq", 39, 12 };      // liquidv1
static const lnet_t NET_TEST = { "tex", "tlq", 19, 23 };    // liquidtestnet

/* ---------- SLIP-77 ---------- */
bool liquid_blinding_key(const uint8_t master[32], const uint8_t *script, size_t script_len,
                         uint8_t priv[32], uint8_t pub[33])
{
    static const uint8_t empty = 0;
    if (!s_ctx || !master || !priv || (!script && script_len)) return false;
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), master, 32,
                        script ? script : &empty, script_len, priv) != 0) return false;
    if (!secp256k1_ec_seckey_verify(s_ctx, priv)) { wipe(priv, 32); return false; }
    if (pub) {
        secp256k1_pubkey pk;
        size_t l = 33;
        if (!secp256k1_ec_pubkey_create(s_ctx, &pk, priv) ||
            !secp256k1_ec_pubkey_serialize(s_ctx, pub, &l, &pk, SECP256K1_EC_COMPRESSED)) {
            wipe(priv, 32);
            return false;
        }
    }
    return true;
}

/* ---------- ct() descriptor parsing ---------- */
static bool lfail(liquid_desc_t *d, const char *msg)
{
    wipe(d->master_blinding_key, sizeof d->master_blinding_key);
    d->ok = false;
    strlcpy_safe(d->error, msg, sizeof d->error);
    return false;
}

static bool starts(const char *s, const char *pre) { return strncmp(s, pre, strlen(pre)) == 0; }

bool liquid_is_ct_descriptor(const char *raw)
{
    if (!raw) return false;
    while (*raw == ' ' || *raw == '\n' || *raw == '\r' || *raw == '\t') raw++;
    return starts(raw, "ct(");
}

static const char *MSG_ONLY =
    "This device watches ct(slip77(...),elwpkh(...)) and ct(slip77(...),elsh(wpkh(...))) Liquid wallets only.";

bool liquid_desc_parse(const char *raw, bool allow_single_key, liquid_desc_t *d)
{
    memset(d, 0, sizeof *d);
    char s[600];
    size_t n = 0;
    for (const char *p = raw ? raw : ""; *p; p++) {
        if (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') continue;
        if (n + 1 >= sizeof s) return lfail(d, "That is too long to be a single-key Liquid descriptor.");
        s[n++] = *p;
    }
    s[n] = 0;
    if (!n) return lfail(d, "No wallet yet. Paste the Liquid descriptor; it starts with ct(slip77(.");

    char given[16] = "";
    char *hash = strrchr(s, '#');
    if (hash) {
        if (strlen(hash + 1) != 8) return lfail(d, "The checksum after # should be 8 characters. Part of the descriptor may have been lost when copying.");
        strlcpy_safe(given, hash + 1, sizeof given);
        *hash = 0;
        n = strlen(s);
    }

    if (!starts(s, "ct(")) {
        if (starts(s, "el") || starts(s, "wpkh(") || starts(s, "sh(") || starts(s, "tr(") || starts(s, "pkh("))
            return lfail(d, "This is not a confidential Liquid descriptor. It should start with ct(slip77(, which is how Liquid wallets such as Bull Bitcoin export it.");
        return lfail(d, "This does not look like a Liquid descriptor. It should start with ct(slip77(.");
    }
    if (n < 4 || s[n - 1] != ')')
        return lfail(d, "The brackets do not close properly. Part of the descriptor may have been cut off when copying.");

    // Blinding key: slip77(<64 hex>) only.
    const char *bk = s + 3;
    if (!starts(bk, "slip77(")) {
        if (starts(bk, "elip151"))
            return lfail(d, "This descriptor uses an elip151 blinding key. This device supports slip77(...) blinding keys only, the kind Bull Bitcoin exports.");
        if (starts(bk, "slip77"))
            return lfail(d, "slip77() must contain the 64-character master blinding key.");
        return lfail(d, "This descriptor's blinding key is a plain key, not slip77(...). This device supports slip77(...) blinding keys only, the kind Bull Bitcoin exports.");
    }
    const char *hex = bk + 7;
    size_t hl = 0;
    while (hexval(hex[hl]) >= 0) hl++;
    if (hl != 64 || hex[64] != ')')
        return lfail(d, "slip77() must contain exactly one master blinding key of 64 hex characters.");
    if (hex[65] != ',')
        return lfail(d, "After slip77(...) there should be a comma and then the wallet part, for example elwpkh(...).");
    for (int i = 0; i < 32; i++) d->master_blinding_key[i] = (uint8_t)(hexval(hex[2 * i]) << 4 | hexval(hex[2 * i + 1]));

    // The wallet part, without the ")" that closes ct(.
    const char *w = hex + 66;
    char inner[560];
    const char *rest;
    if (starts(w, "elwpkh(")) { d->script = LIQUID_ELWPKH; rest = w + 7; strcpy(inner, "wpkh("); }
    else if (starts(w, "wpkh(")) { d->script = LIQUID_ELWPKH; rest = w + 5; strcpy(inner, "wpkh("); }
    else if (starts(w, "elsh(wpkh(")) { d->script = LIQUID_ELSH_WPKH; rest = w + 10; strcpy(inner, "sh(wpkh("); }
    else if (starts(w, "sh(wpkh(")) { d->script = LIQUID_ELSH_WPKH; rest = w + 8; strcpy(inner, "sh(wpkh("); }
    else if (starts(w, "eltr(") || starts(w, "tr("))
        return lfail(d, "Taproot (eltr) Liquid wallets are not supported yet. This device watches elwpkh and elsh(wpkh) wallets.");
    else if (starts(w, "elwsh(") || starts(w, "wsh(") || starts(w, "elsh(") || starts(w, "sh(") ||
             starts(w, "elmulti") || starts(w, "multi") || starts(w, "sortedmulti"))
        return lfail(d, "This looks like a multisig or script wallet. This device watches single-key Liquid wallets only: elwpkh and elsh(wpkh).");
    else if (starts(w, "elpkh(") || starts(w, "pkh("))
        return lfail(d, "Legacy elpkh wallets are not supported. This device watches elwpkh and elsh(wpkh) wallets.");
    else
        return lfail(d, MSG_ONLY);
    size_t restlen = (size_t)(s + n - 1 - rest);
    if (restlen + 16 > sizeof inner) return lfail(d, "That is too long to be a single-key Liquid descriptor.");

    for (size_t i = 1; i + 3 <= restlen; i++)
        if (!strncmp(rest + i, "prv", 3) && strchr("xtyzuvXTYZUV", rest[i - 1]))
            return lfail(d, "This contains a private key. Paste the watch-only descriptor instead.");

    // The key: optional [origin], then an extended public key, then the path.
    const char *key = rest;
    if (*key == '[') {
        const char *e = memchr(key, ']', restlen);
        if (!e) return lfail(d, "The key origin in square brackets is not closed.");
        key = e + 1;
    }
    size_t klen = strspn(key, B58);
    if (key[0] == '0' && (key[1] == '2' || key[1] == '3' || key[1] == '4') && strspn(key, "0123456789abcdefABCDEF") >= 66)
        return lfail(d, "This descriptor has a single public key, not an extended public key (xpub), so it covers one address only. Export the wallet descriptor with its xpub.");
    if (klen < 4 || !strchr("xyztuvYZUV", key[0]) || strncmp(key + 1, "pub", 3) != 0)
        return lfail(d, "No extended public key found. A Liquid descriptor looks like ct(slip77(...),elwpkh([fingerprint/84h/1776h/0h]xpub.../<0;1>/*)).");

    // Hand the plain wpkh(...) / sh(wpkh(...)) form to btc.c. A key without a path gets /0/* so that
    // desc_parse accepts it; for a single-key descriptor only the key itself is used.
    size_t il = strlen(inner);
    memcpy(inner + il, rest, restlen);
    il += restlen;
    inner[il] = 0;
    const char *after = key + klen;
    d->single_key = (*after == ')');
    if (d->single_key) {
        if (!allow_single_key)
            return lfail(d, "This describes a single key, so it covers one address. Add /<0;1>/* after the key to watch the whole wallet.");
        size_t at = (size_t)(after - rest) + strlen(d->script == LIQUID_ELWPKH ? "wpkh(" : "sh(wpkh(");
        memmove(inner + at + 4, inner + at, il - at + 1);
        memcpy(inner + at, "/0/*", 4);
    }
    if (!desc_parse(inner, "wpkh", &d->key)) {
        char e[sizeof d->error];
        strlcpy_safe(e, d->key.error, sizeof e);
        return lfail(d, e);
    }
    if (d->key.bare) return lfail(d, MSG_ONLY);
    d->testnet = d->key.testnet;
    d->both_chains = !d->single_key && d->key.both_chains;
    d->change_only = !d->single_key && d->key.change_only;

    char calc[9];
    if (!desc_checksum(s, calc)) return lfail(d, "The descriptor has a character that does not belong in one.");
    if (given[0] && strcmp(given, calc) != 0)
        return lfail(d, "The checksum after # does not match. A character is probably wrong or missing; copy the descriptor again.");
    strcpy(d->checksum, calc);
    d->ok = true;
    return true;
}

bool liquid_address(liquid_desc_t *d, int chain, uint32_t idx, liquid_addr_t *out)
{
    memset(out, 0, sizeof *out);
    if (!s_ctx || !d || !d->ok || chain < 0 || chain > 1 || idx >= 0x80000000UL) return false;
    uint8_t pub[33];
    if (d->single_key) {
        if (chain != 0 || idx != 0) return false;
        memcpy(pub, d->key.pubkey, 33);
    } else if (!wallet_pubkey(&d->key, chain, idx, pub)) {
        return false;
    }
    const lnet_t *net = d->testnet ? &NET_TEST : &NET_MAIN;
    uint8_t h[20];
    hash160(pub, 33, h);
    if (d->script == LIQUID_ELWPKH) {
        out->script[0] = 0x00; out->script[1] = 0x14;
        memcpy(out->script + 2, h, 20);
        out->script_len = 22;
    } else {
        uint8_t redeem[22] = {0x00, 0x14}, sh[20];
        memcpy(redeem + 2, h, 20);
        hash160(redeem, 22, sh);
        out->script[0] = 0xa9; out->script[1] = 0x14;
        memcpy(out->script + 2, sh, 20);
        out->script[22] = 0x87;
        out->script_len = 23;
    }
    if (!liquid_blinding_key(d->master_blinding_key, out->script, out->script_len, out->blinding_priv, out->blinding_pub))
        return false;
    bool ok;
    if (d->script == LIQUID_ELWPKH) {
        uint8_t payload[53];
        memcpy(payload, out->blinding_pub, 33);
        memcpy(payload + 33, out->script + 2, 20);
        ok = segwit_v0_encode(net->hrp, false, out->script + 2, 20, out->address, sizeof out->address) &&
             segwit_v0_encode(net->blech_hrp, true, payload, 53, out->confidential, sizeof out->confidential);
    } else {
        // Elements src/key_io.cpp: blinded prefix, script prefix, blinding pubkey, script hash.
        uint8_t plain[21], conf[55];
        plain[0] = net->p2sh;
        memcpy(plain + 1, out->script + 2, 20);
        conf[0] = net->blinded;
        conf[1] = net->p2sh;
        memcpy(conf + 2, out->blinding_pub, 33);
        memcpy(conf + 35, out->script + 2, 20);
        ok = b58check_encode(plain, 21, out->address, sizeof out->address) &&
             b58check_encode(conf, 55, out->confidential, sizeof out->confidential);
    }
    if (!ok) { wipe(out->blinding_priv, 32); return false; }
    return true;
}

/* ---------- Elements transaction parser ---------- */
// Serialization per Elements src/primitives/transaction.h (elements mode): version, flags byte,
// inputs (outpoint, scriptSig, sequence, asset issuance if flagged), outputs (asset, value, nonce,
// scriptPubKey), locktime, then if flags & 1: per input (issuance amount proof, inflation keys proof,
// script witness stack, peg-in witness stack) and per output (surjection proof, range proof).
typedef struct {
    const uint8_t *p, *end;
    bool bad;
} rd_t;

static bool rd_take(rd_t *r, size_t n, const uint8_t **out)
{
    if (r->bad || (size_t)(r->end - r->p) < n) { r->bad = true; return false; }
    if (out) *out = r->p;
    r->p += n;
    return true;
}

static size_t rd_left(const rd_t *r) { return (size_t)(r->end - r->p); }

// Compact size, canonical and at most 0x02000000 as Elements' ReadCompactSize requires.
static uint64_t rd_varint(rd_t *r)
{
    const uint8_t *b;
    if (!rd_take(r, 1, &b)) return 0;
    if (b[0] < 0xfd) return b[0];
    size_t n = b[0] == 0xfd ? 2 : b[0] == 0xfe ? 4 : 8;
    const uint8_t *q;
    if (!rd_take(r, n, &q)) return 0;
    uint64_t v = 0;
    for (size_t i = n; i > 0; i--) v = (v << 8) | q[i - 1];
    uint64_t min = n == 2 ? 0xfd : n == 4 ? 0x10000 : 0x100000000ULL;
    if (v < min || v > 0x02000000) { r->bad = true; return 0; }
    return v;
}

static bool rd_bytes(rd_t *r, const uint8_t **p, size_t *len)
{
    uint64_t n = rd_varint(r);
    if (r->bad || n > rd_left(r)) { r->bad = true; return false; }
    if (len) *len = (size_t)n;
    return rd_take(r, (size_t)n, p);
}

// A confidential field: 0x00 null (1 byte), 0x01 explicit (explicit_len bytes), or a commitment with
// prefix pa or pb (33 bytes). Any other prefix is invalid, as in Elements.
static bool rd_commit(rd_t *r, size_t explicit_len, uint8_t pa, uint8_t pb, const uint8_t **p, size_t *len)
{
    if (r->bad || r->p >= r->end) { r->bad = true; return false; }
    uint8_t v = *r->p;
    size_t n = v == 0 ? 1 : v == 1 ? explicit_len : (v == pa || v == pb) ? 33 : 0;
    if (!n) { r->bad = true; return false; }
    if (len) *len = n;
    return rd_take(r, n, p);
}

static bool rd_skip_stack(rd_t *r)
{
    uint64_t items = rd_varint(r);
    if (r->bad || items > rd_left(r)) { r->bad = true; return false; }
    for (uint64_t i = 0; i < items && !r->bad; i++) rd_bytes(r, NULL, NULL);
    return !r->bad;
}

static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

liquid_err_t liquid_tx_output(const uint8_t *tx, size_t len, uint32_t vout, liquid_tx_info_t *info, liquid_txout_t *out)
{
    if (info) memset(info, 0, sizeof *info);
    if (out) memset(out, 0, sizeof *out);
    if (!tx) return LIQUID_ERR_ARG;
    rd_t r = { tx, tx + len, false };
    const uint8_t *b;
    if (!rd_take(&r, 4, &b)) return LIQUID_ERR_TX;
    uint32_t version = le32(b);
    if (!rd_take(&r, 1, &b)) return LIQUID_ERR_TX;
    uint8_t flags = b[0];
    if (flags & ~1u) return LIQUID_ERR_TX;

    uint64_t nin = rd_varint(&r);
    if (r.bad || nin > rd_left(&r) / 41) return LIQUID_ERR_TX;      // an input is at least 41 bytes
    for (uint64_t i = 0; i < nin && !r.bad; i++) {
        rd_take(&r, 32, NULL);
        if (!rd_take(&r, 4, &b)) break;
        uint32_t n = le32(b);
        bool issuance = n != 0xffffffffUL && (n & 0x80000000UL);
        rd_bytes(&r, NULL, NULL);                  // scriptSig
        rd_take(&r, 4, NULL);                      // sequence
        if (issuance) {
            rd_take(&r, 64, NULL);                 // asset blinding nonce, asset entropy
            rd_commit(&r, 9, 8, 9, NULL, NULL);    // amount
            rd_commit(&r, 9, 8, 9, NULL, NULL);    // inflation keys
        }
    }
    if (r.bad) return LIQUID_ERR_TX;

    uint64_t nout = rd_varint(&r);
    if (r.bad || nout > rd_left(&r) / 4) return LIQUID_ERR_TX;      // an output is at least 4 bytes
    for (uint64_t i = 0; i < nout && !r.bad; i++) {
        liquid_txout_t o = {0};
        rd_commit(&r, 33, 10, 11, &o.asset, &o.asset_len);
        rd_commit(&r, 9, 8, 9, &o.value, &o.value_len);
        rd_commit(&r, 33, 2, 3, &o.nonce, &o.nonce_len);
        rd_bytes(&r, &o.script, &o.script_len);
        if (!r.bad && out && i == vout) {
            out->asset = o.asset; out->asset_len = o.asset_len;
            out->value = o.value; out->value_len = o.value_len;
            out->nonce = o.nonce; out->nonce_len = o.nonce_len;
            out->script = o.script; out->script_len = o.script_len;
        }
    }
    if (!rd_take(&r, 4, &b)) return LIQUID_ERR_TX;
    uint32_t locktime = le32(b);
    const uint8_t *base_end = r.p;

    if (flags & 1) {
        for (uint64_t i = 0; i < nin && !r.bad; i++) {
            rd_bytes(&r, NULL, NULL);              // issuance amount range proof
            rd_bytes(&r, NULL, NULL);              // inflation keys range proof
            rd_skip_stack(&r);                     // script witness
            rd_skip_stack(&r);                     // peg-in witness
        }
        for (uint64_t i = 0; i < nout && !r.bad; i++) {
            const uint8_t *sp = NULL, *rp = NULL;
            size_t sl = 0, rl = 0;
            rd_bytes(&r, &sp, &sl);
            rd_bytes(&r, &rp, &rl);
            if (!r.bad && out && i == vout) {
                out->surjection_proof = sl ? sp : NULL; out->surjection_proof_len = sl;
                out->range_proof = rl ? rp : NULL; out->range_proof_len = rl;
            }
        }
    }
    if (r.bad || r.p != r.end) {
        if (out) memset(out, 0, sizeof *out);
        return LIQUID_ERR_TX;
    }
    if (info) {
        info->version = version;
        info->locktime = locktime;
        info->n_inputs = (uint32_t)nin;
        info->n_outputs = (uint32_t)nout;
        info->has_witness = flags & 1;
        info->size = len;
        info->base_size = (size_t)(base_end - tx);
        // txid: double SHA-256 of the serialization without witness, where the flags byte is 0.
        uint8_t h[32];
        mbedtls_sha256_context c;
        mbedtls_sha256_init(&c);
        mbedtls_sha256_starts(&c, 0);
        mbedtls_sha256_update(&c, tx, 4);
        mbedtls_sha256_update(&c, (const uint8_t *)"\0", 1);
        mbedtls_sha256_update(&c, tx + 5, (size_t)(base_end - tx - 5));
        mbedtls_sha256_finish(&c, h);
        mbedtls_sha256_free(&c);
        sha256(h, 32, h);
        reverse32(h, info->txid);
    }
    if (out && vout >= nout) return LIQUID_ERR_NO_OUTPUT;
    return LIQUID_OK;
}

/* ---------- unblinding ---------- */
static uint64_t be64(const uint8_t *b)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | b[i];
    return v;
}

static bool is_lbtc(const uint8_t asset_display[32])
{
    return memcmp(asset_display, LIQUID_LBTC_ASSET, 32) == 0 || memcmp(asset_display, LIQUID_TESTNET_LBTC_ASSET, 32) == 0;
}

liquid_err_t liquid_unblind_txout(const liquid_txout_t *o, const uint8_t blinding_priv[32], liquid_unblinded_t *res)
{
    if (!res) return LIQUID_ERR_ARG;
    memset(res, 0, sizeof *res);
    if (!o || !o->asset || !o->value) return LIQUID_ERR_ARG;
    bool asset_explicit = o->asset_len == 33 && o->asset[0] == 1;
    bool asset_committed = o->asset_len == 33 && (o->asset[0] == 10 || o->asset[0] == 11);

    // Explicit output: nothing to unblind.
    if (o->value_len == 9 && o->value[0] == 1) {
        if (!asset_explicit) return LIQUID_ERR_UNSUPPORTED;     // blinded asset with an explicit value
        res->value = be64(o->value + 1);
        reverse32(o->asset + 1, res->asset);
        res->confidential = false;
        return LIQUID_OK;
    }
    if (o->value_len != 33 || (o->value[0] != 8 && o->value[0] != 9)) return LIQUID_ERR_UNSUPPORTED;  // null value
    if (!asset_explicit && !asset_committed) return LIQUID_ERR_UNSUPPORTED;
    if (!o->nonce || o->nonce_len != 33 || (o->nonce[0] != 2 && o->nonce[0] != 3)) return LIQUID_ERR_UNSUPPORTED;
    if (!s_ctx || !blinding_priv || !secp256k1_ec_seckey_verify(s_ctx, blinding_priv)) return LIQUID_ERR_ARG;
    if (!o->range_proof || !o->range_proof_len) return LIQUID_ERR_BAD_PROOF;

    secp256k1_pubkey eph;
    secp256k1_generator gen;
    secp256k1_pedersen_commitment commit;
    if (!secp256k1_ec_pubkey_parse(s_ctx, &eph, o->nonce, 33)) return LIQUID_ERR_BAD_PROOF;
    if (asset_committed ? !secp256k1_generator_parse(s_ctx, &gen, o->asset)
                        : !secp256k1_generator_generate(s_ctx, &gen, o->asset + 1)) return LIQUID_ERR_BAD_PROOF;
    if (!secp256k1_pedersen_commitment_parse(s_ctx, &commit, o->value)) return LIQUID_ERR_BAD_PROOF;
    int exp, mant;
    uint64_t minv, maxv;
    if (!secp256k1_rangeproof_info(s_ctx, &exp, &mant, &minv, &maxv, o->range_proof, o->range_proof_len))
        return LIQUID_ERR_BAD_PROOF;

    // Nonce = SHA256(ECDH), where secp256k1_ecdh already hashes the compressed shared point
    // (Elements CKey::ECDH + blind.cpp; SLIP-77 "nonce := SHA256(SHA256(shared))").
    uint8_t shared[32], nonce[32], vbf[32], msg[64], g1[33], g2[33];
    size_t msg_len = sizeof msg;
    uint64_t value = 0;
    secp256k1_generator regen;
    bool unspendable = o->script_len > 0 && o->script[0] == 0x6a;       // OP_RETURN
    liquid_err_t rc = LIQUID_ERR_NOT_OURS;
    if (!secp256k1_ecdh(s_ctx, shared, &eph, blinding_priv, NULL, NULL)) { rc = LIQUID_ERR_BAD_PROOF; goto done; }
    sha256(shared, 32, nonce);
    if (!secp256k1_rangeproof_rewind(s_ctx, vbf, &value, msg, &msg_len, nonce, &minv, &maxv, &commit,
                                     o->range_proof, o->range_proof_len,
                                     o->script_len ? o->script : NULL, o->script_len, &gen))
        goto done;
    // The message is asset id || asset blinding factor; they must reproduce the asset commitment.
    rc = LIQUID_ERR_BAD_PROOF;
    if (msg_len != sizeof msg) goto done;
    if (!secp256k1_generator_generate_blinded(s_ctx, &regen, msg, msg + 32)) goto done;
    secp256k1_generator_serialize(s_ctx, g1, &gen);
    secp256k1_generator_serialize(s_ctx, g2, &regen);
    if (memcmp(g1, g2, 33) != 0) goto done;
    reverse32(msg, res->asset);
    if ((!unspendable && value == 0) || (is_lbtc(res->asset) && value > MAX_MONEY)) {
        memset(res->asset, 0, sizeof res->asset);
        goto done;
    }
    res->value = value;
    res->confidential = true;
    rc = LIQUID_OK;
done:
    wipe(shared, sizeof shared);
    wipe(nonce, sizeof nonce);
    wipe(vbf, sizeof vbf);
    wipe(msg, sizeof msg);
    return rc;
}

liquid_err_t liquid_unblind_output(const uint8_t *tx, size_t len, uint32_t vout,
                                   const uint8_t blinding_priv[32], liquid_unblinded_t *res)
{
    if (res) memset(res, 0, sizeof *res);
    liquid_txout_t o;
    liquid_err_t e = liquid_tx_output(tx, len, vout, NULL, &o);
    if (e != LIQUID_OK) return e;
    return liquid_unblind_txout(&o, blinding_priv, res);
}

/* ---------- self-test ---------- */
#include "liquid_vectors.h"
#ifdef ESP_PLATFORM
#include "esp_timer.h"
static int64_t now_us(void) { return esp_timer_get_time(); }
#else
#include <time.h>
static int64_t now_us(void) { return (int64_t)clock() * 1000000 / CLOCKS_PER_SEC; }
#endif

static bool check_desc(const char *desc, const char *addr, const char *conf)
{
    static liquid_desc_t d;
    static liquid_addr_t a;
    if (!liquid_desc_parse(desc, true, &d)) { pb_log("liquid selftest: parse failed: %.80s", d.error); return false; }
    bool ok = liquid_address(&d, 0, 0, &a) && !strcmp(a.address, addr) && !strcmp(a.confidential, conf);
    if (!ok) pb_log("liquid selftest: got %s %s", a.address, a.confidential);
    wipe(&d, sizeof d);
    wipe(&a, sizeof a);
    return ok;
}

bool liquid_selftest(void)
{
    liquid_init();
    if (!s_ctx) { pb_log("liquid selftest: no secp256k1 context"); return false; }
    bool addr =
        check_desc(LV_ELIP150_6, "ex1qtfsllr4h4t9rqyxmjl4a5asjzcgt0qyktcafre",
                   "lq1qqdx5wnttttzulcs6ujlg9pfts6mp3r4sdwg5ekdej566n5wxzk88vknpl78t02k2xqgdh9ltmfmpy9ssk7qfvr33xa22hpw23") &&
        check_desc(LV_ELIP150_7, "Gq6kpy2HiNgsyQVpBsuBKAPRFiir23qKro",
                   "VJLFGQ17aGa3WSVEVyxzDktD9SFixJjfSmqVq8xaWmR9X6gFbiF95KFwKA41PBhu3jNTxJFKTUphHL8J");
    static liquid_desc_t d;
    bool sum = !liquid_desc_parse(LV_ELIP150_6_BADSUM, true, &d) &&
               liquid_desc_parse(LV_ELIP150_6_NOSUM, true, &d) && !strcmp(d.checksum, "545pl285");
    wipe(&d, sizeof d);

    liquid_tx_info_t info;
    liquid_txout_t o;
    liquid_unblinded_t u;
    bool tx = liquid_tx_output(LV_TX, sizeof LV_TX, 0, &info, &o) == LIQUID_OK &&
              memcmp(info.txid, LV_TX_TXID, 32) == 0 && info.n_outputs == 2;
    int64_t t0 = now_us();
    bool unblind = liquid_unblind_output(LV_TX, sizeof LV_TX, 0, LV_BLINDING_KEY, &u) == LIQUID_OK &&
                   u.confidential && u.value == LV_VALUE && memcmp(u.asset, LV_ASSET, 32) == 0;
    int64_t t1 = now_us();
    uint8_t wrong[32];
    memcpy(wrong, LV_BLINDING_KEY, 32);
    wrong[31] ^= 1;
    bool wrongkey = liquid_unblind_output(LV_TX, sizeof LV_TX, 0, wrong, &u) == LIQUID_ERR_NOT_OURS;
    bool expl = liquid_unblind_output(LV_TX, sizeof LV_TX, 1, wrong, &u) == LIQUID_OK && !u.confidential &&
                u.value == 250 && memcmp(u.asset, LIQUID_LBTC_ASSET, 32) == 0;
    pb_log("liquid selftest: addresses %s, checksum %s, tx %s, unblind %s (%d ms, 36-bit proof), wrong key %s, explicit %s",
           addr ? "ok" : "FAIL", sum ? "ok" : "FAIL", tx ? "ok" : "FAIL", unblind ? "ok" : "FAIL",
           (int)((t1 - t0) / 1000), wrongkey ? "ok" : "FAIL", expl ? "ok" : "FAIL");
    return addr && sum && tx && unblind && wrongkey && expl;
}
