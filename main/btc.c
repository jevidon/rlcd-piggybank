// Watch-only Bitcoin wallet maths: descriptor parsing, BIP32 public derivation and address encoding.
// Public keys only. Nothing in here can sign or spend.
#include "btc.h"
#include "util.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/ecp.h"
#include "mbedtls/bignum.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ripemd160.h"

static mbedtls_ecp_group s_grp;
static SemaphoreHandle_t s_mtx;

void btc_init(void)
{
    mbedtls_ecp_group_init(&s_grp);
    mbedtls_ecp_group_load(&s_grp, MBEDTLS_ECP_DP_SECP256K1);
    s_mtx = xSemaphoreCreateMutex();
}

const char *script_name(script_t s)
{
    switch (s) {
    case SCRIPT_PKH: return "pkh";
    case SCRIPT_SH_WPKH: return "sh-wpkh";
    case SCRIPT_WPKH: return "wpkh";
    default: return "tr";
    }
}

/* ---------- hashes ---------- */
static void sha256(const uint8_t *d, size_t n, uint8_t out[32]) { mbedtls_sha256(d, n, out, 0); }
static void sha256d(const uint8_t *d, size_t n, uint8_t out[32]) { uint8_t t[32]; sha256(d, n, t); sha256(t, 32, out); }
static void hash160(const uint8_t *d, size_t n, uint8_t out[20]) { uint8_t t[32]; sha256(d, n, t); mbedtls_ripemd160(t, 32, out); }
static void tagged_hash(const char *tag, const uint8_t *msg, size_t n, uint8_t out[32])
{
    uint8_t th[32], buf[64 + 64];
    sha256((const uint8_t *)tag, strlen(tag), th);
    memcpy(buf, th, 32);
    memcpy(buf + 32, th, 32);
    memcpy(buf + 64, msg, n);     // n <= 64 for our uses
    sha256(buf, 64 + n, out);
}

/* ---------- base58 ---------- */
static const char B58[] = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";

// Decodes into exactly outlen bytes (big-endian, left padded). False on bad characters or overflow.
static bool b58_decode(const char *s, uint8_t *out, size_t outlen)
{
    memset(out, 0, outlen);
    for (; *s; s++) {
        const char *p = strchr(B58, *s);
        if (!p) return false;
        uint32_t carry = (uint32_t)(p - B58);
        for (int i = (int)outlen - 1; i >= 0; i--) {
            carry += 58u * out[i];
            out[i] = carry & 0xff;
            carry >>= 8;
        }
        if (carry) return false;
    }
    return true;
}

static void b58_encode(const uint8_t *data, size_t len, char *out, size_t outlen)
{
    uint8_t digits[128] = {0};          // enough for an 82-byte extended key (112 digits)
    size_t nd = 1;
    for (size_t i = 0; i < len; i++) {
        uint32_t carry = data[i];
        for (size_t j = 0; j < nd; j++) {
            carry += (uint32_t)digits[j] << 8;
            digits[j] = carry % 58;
            carry /= 58;
        }
        while (carry && nd < sizeof digits) { digits[nd++] = carry % 58; carry /= 58; }
    }
    size_t o = 0;
    for (size_t i = 0; i < len && data[i] == 0 && o + 1 < outlen; i++) out[o++] = '1';
    for (size_t j = nd; j > 0 && o + 1 < outlen; j--) out[o++] = B58[digits[j - 1]];
    out[o] = 0;
}

static void b58check(uint8_t version, const uint8_t h[20], char *out, size_t outlen)
{
    uint8_t buf[25], chk[32];
    buf[0] = version;
    memcpy(buf + 1, h, 20);
    sha256d(buf, 21, chk);
    memcpy(buf + 21, chk, 4);
    b58_encode(buf, 25, out, outlen);
}

/* ---------- bech32 / bech32m ---------- */
static uint32_t polymod_step(uint32_t pre)
{
    uint8_t b = pre >> 25;
    return ((pre & 0x1FFFFFF) << 5) ^
           (-((b >> 0) & 1) & 0x3b6a57b2UL) ^
           (-((b >> 1) & 1) & 0x26508e6dUL) ^
           (-((b >> 2) & 1) & 0x1ea119faUL) ^
           (-((b >> 3) & 1) & 0x3d4233ddUL) ^
           (-((b >> 4) & 1) & 0x2a1462b3UL);
}

static void segwit_address(const char *hrp, int witver, const uint8_t *prog, size_t proglen, char *out, size_t outlen)
{
    static const char CS[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
    uint8_t data[1 + 52];
    size_t n = 0;
    data[n++] = witver;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < proglen; i++) {
        acc = (acc << 8) | prog[i];
        bits += 8;
        while (bits >= 5) { bits -= 5; data[n++] = (acc >> bits) & 31; }
    }
    if (bits) data[n++] = (acc << (5 - bits)) & 31;

    char buf[100];
    size_t o = 0;
    uint32_t chk = 1;
    for (const char *p = hrp; *p; p++) chk = polymod_step(chk) ^ (*p >> 5);
    chk = polymod_step(chk);
    for (const char *p = hrp; *p; p++) { chk = polymod_step(chk) ^ (*p & 0x1f); buf[o++] = *p; }
    buf[o++] = '1';
    for (size_t i = 0; i < n; i++) { chk = polymod_step(chk) ^ data[i]; buf[o++] = CS[data[i]]; }
    for (int i = 0; i < 6; i++) chk = polymod_step(chk);
    chk ^= witver == 0 ? 1 : 0x2bc830a3UL;
    for (int i = 0; i < 6; i++) buf[o++] = CS[(chk >> ((5 - i) * 5)) & 0x1f];
    buf[o] = 0;
    strlcpy_safe(out, buf, outlen);
}

// Returns 1 for bech32, 2 for bech32m, 0 when s is not bech32 at all, -1 for mixed case, -2 for a failed checksum.
// hrp comes back in lower case; data holds the 5-bit values without the checksum.
static int bech32_decode(const char *s, char *hrp, size_t hrpn, uint8_t *data, size_t *dlen)
{
    static const char CS[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
    size_t n = strlen(s);
    if (n < 8 || n > 90) return 0;
    bool lower = false, upper = false;
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 33 || ch > 126) return 0;
        if (ch >= 'a' && ch <= 'z') lower = true;
        if (ch >= 'A' && ch <= 'Z') upper = true;
    }
    if (lower && upper) return -1;
    const char *sep = strrchr(s, '1');
    if (!sep) return 0;
    size_t hl = (size_t)(sep - s), dl = n - hl - 1;
    if (hl < 1 || hl >= hrpn || dl < 6) return 0;
    for (size_t i = 0; i < hl; i++) { char c = s[i]; hrp[i] = (c >= 'A' && c <= 'Z') ? c + 32 : c; }
    hrp[hl] = 0;
    uint32_t chk = 1;
    for (size_t i = 0; i < hl; i++) chk = polymod_step(chk) ^ ((uint8_t)hrp[i] >> 5);
    chk = polymod_step(chk);
    for (size_t i = 0; i < hl; i++) chk = polymod_step(chk) ^ ((uint8_t)hrp[i] & 0x1f);
    for (size_t i = 0; i < dl; i++) {
        char c = sep[1 + i];
        if (c >= 'A' && c <= 'Z') c += 32;
        const char *p = strchr(CS, c);
        if (!p) return 0;
        data[i] = (uint8_t)(p - CS);
        chk = polymod_step(chk) ^ data[i];
    }
    *dlen = dl - 6;
    if (chk == 1) return 1;
    if (chk == 0x2bc830a3UL) return 2;
    return -2;
}

static bool addr_fail(btc_addr_t *o, const char *msg)
{
    o->ok = false;
    strlcpy_safe(o->error, msg, sizeof o->error);
    return false;
}

const char *addr_type_name(addr_type_t t)
{
    switch (t) {
    case ADDR_P2PKH: return "Legacy";
    case ADDR_P2SH: return "Nested SegWit or script";
    case ADDR_P2WPKH: return "Native SegWit";
    case ADDR_P2WSH: return "SegWit script";
    default: return "Taproot";
    }
}

bool addr_parse(const char *raw, btc_addr_t *o)
{
    memset(o, 0, sizeof *o);
    char s[100];
    size_t n = 0;
    const char *p = raw ? raw : "";
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    if (strncasecmp(p, "bitcoin:", 8) == 0) p += 8;                 // a payment link: keep the address part
    for (; *p && *p != '?'; p++) {
        if (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') continue;
        if (n + 1 >= sizeof s) return addr_fail(o, "That is too long to be a Bitcoin address.");
        s[n++] = *p;
    }
    s[n] = 0;
    if (!n) return addr_fail(o, "Paste a Bitcoin address.");

    if (strncasecmp(s, "bc1", 3) == 0 || strncasecmp(s, "tb1", 3) == 0 || strncasecmp(s, "bcrt1", 5) == 0) {
        char hrp[8];
        uint8_t d[90], prog[40];
        size_t dl = 0, pl = 0;
        int enc = bech32_decode(s, hrp, sizeof hrp, d, &dl);
        if (enc == -1) return addr_fail(o, "The address mixes capital and small letters, which a real address never does. Copy it again.");
        if (enc == -2) return addr_fail(o, "The address has a mistake in it: its built-in check fails. A character is probably wrong or missing; copy it again.");
        if (enc == 0 || dl < 1) return addr_fail(o, "That is not a valid Bitcoin address. Part of it may have been lost when copying.");
        if (!strcmp(hrp, "bcrt")) return addr_fail(o, "That is a regtest address. The device works with mainnet, testnet4 and signet.");
        if (strcmp(hrp, "bc") != 0 && strcmp(hrp, "tb") != 0) return addr_fail(o, "That is not a Bitcoin address.");
        int ver = d[0];
        if (ver > 16) return addr_fail(o, "That is not a valid Bitcoin address.");
        uint32_t acc = 0;
        int bits = 0;
        for (size_t i = 1; i < dl; i++) {
            acc = (acc << 5) | d[i];
            bits += 5;
            while (bits >= 8) {
                bits -= 8;
                if (pl >= sizeof prog) return addr_fail(o, "That is not a valid Bitcoin address.");
                prog[pl++] = (acc >> bits) & 0xff;
            }
        }
        if (bits >= 5 || ((acc << (8 - bits)) & 0xff)) return addr_fail(o, "That is not a valid Bitcoin address.");
        if (pl < 2 || pl > 40 || (ver == 0 && pl != 20 && pl != 32)) return addr_fail(o, "That is not a valid Bitcoin address. Part of it may have been lost when copying.");
        if ((ver == 0 && enc != 1) || (ver != 0 && enc != 2)) return addr_fail(o, "The address has a mistake in it: its built-in check fails. Copy it again.");
        if (ver == 0) o->type = pl == 20 ? ADDR_P2WPKH : ADDR_P2WSH;
        else if (ver == 1 && pl == 32) o->type = ADDR_P2TR;
        else return addr_fail(o, "That address uses a newer kind of SegWit that this device does not know yet.");
        o->testnet = !strcmp(hrp, "tb");
        for (size_t i = 0; i <= n; i++) o->addr[i] = (s[i] >= 'A' && s[i] <= 'Z') ? s[i] + 32 : s[i];
        o->ok = true;
        return true;
    }

    if (n < 25 || n > 35 || strspn(s, B58) != n) return addr_fail(o, "That is not a Bitcoin address.");
    uint8_t b[25], chk[32];
    if (!b58_decode(s, b, sizeof b)) return addr_fail(o, "That is not a valid Bitcoin address. Part of it may have been lost when copying.");
    sha256d(b, 21, chk);
    if (memcmp(chk, b + 21, 4) != 0) return addr_fail(o, "The address has a mistake in it: its built-in check fails. A character is probably wrong or missing; copy it again.");
    char again[40];
    b58check(b[0], b + 1, again, sizeof again);
    if (strcmp(again, s) != 0) return addr_fail(o, "That is not a valid Bitcoin address.");
    switch (b[0]) {
    case 0x00: o->type = ADDR_P2PKH; break;
    case 0x05: o->type = ADDR_P2SH; break;
    case 0x6f: o->type = ADDR_P2PKH; o->testnet = true; break;
    case 0xc4: o->type = ADDR_P2SH; o->testnet = true; break;
    default: return addr_fail(o, "That is not a Bitcoin address.");
    }
    strlcpy_safe(o->addr, s, sizeof o->addr);
    o->ok = true;
    return true;
}

/* ---------- descriptor checksum ---------- */
static bool descsum(const char *s, char out[9])
{
    static const char IN[] = "0123456789()[],'/*abcdefgh@:$%{}IJKLMNOPQRSTUVWXYZ&+-.;<=>?!^_|~ijklmnopqrstuvwxyzABCDEFGH`#\"\\ ";
    static const char OUT[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
    static const uint64_t GEN[5] = {0xf5dee51989ULL, 0xa9fdca3312ULL, 0x1bab10e32dULL, 0x3706b1677aULL, 0x644d626ffdULL};
    uint64_t c = 1;
    int cls = 0, n = 0;
#define FEED(v) do { uint64_t top = c >> 35; c = ((c & 0x7ffffffffULL) << 5) ^ (uint64_t)(v); \
        for (int gi = 0; gi < 5; gi++) if ((top >> gi) & 1) c ^= GEN[gi]; } while (0)
    for (; *s; s++) {
        const char *p = strchr(IN, *s);
        if (!p) return false;
        int pos = (int)(p - IN);
        FEED(pos & 31);
        cls = cls * 3 + (pos >> 5);
        if (++n == 3) { FEED(cls); cls = 0; n = 0; }
    }
    if (n > 0) FEED(cls);
    for (int i = 0; i < 8; i++) FEED(0);
#undef FEED
    c ^= 1;
    for (int i = 0; i < 8; i++) out[i] = OUT[(c >> (5 * (7 - i))) & 31];
    out[8] = 0;
    return true;
}

bool desc_checksum(const char *body, char out[9]) { return descsum(body, out); }

/* ---------- descriptor parsing ---------- */
static bool fail(wallet_desc_t *o, const char *msg)
{
    o->ok = false;
    strlcpy_safe(o->error, msg, sizeof o->error);
    return false;
}

static bool starts(const char *s, const char *pre) { return strncmp(s, pre, strlen(pre)) == 0; }

bool desc_parse(const char *raw, const char *script_hint, wallet_desc_t *o)
{
    memset(o, 0, sizeof *o);
    char s[480];
    size_t n = 0;
    for (const char *p = raw ? raw : ""; *p; p++) {
        if (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') continue;
        if (n + 1 >= sizeof s) return fail(o, "That is too long to be a single-key descriptor.");
        s[n++] = *p;
    }
    s[n] = 0;
    if (!n) return fail(o, "No wallet yet. Paste a descriptor or an extended public key.");
    for (char *p = s + 1; *p; p++)
        if (strncasecmp(p, "prv", 3) == 0 && strchr("xtyzuvXTYZUV", p[-1]))
            return fail(o, "This contains a private key. Paste the watch-only descriptor instead.");

    char given[16] = "";
    char *hash = strrchr(s, '#');
    if (hash) { strlcpy_safe(given, hash + 1, sizeof given); *hash = 0; }
    char body[480];
    strcpy(body, s);

    char *inner = s;
    int script = -1;
    const char *close = "";
    if (starts(s, "sh(wpkh(")) { script = SCRIPT_SH_WPKH; inner = s + 8; close = "))"; }
    else if (starts(s, "wpkh(")) { script = SCRIPT_WPKH; inner = s + 5; close = ")"; }
    else if (starts(s, "pkh(")) { script = SCRIPT_PKH; inner = s + 4; close = ")"; }
    else if (starts(s, "tr(")) { script = SCRIPT_TR; inner = s + 3; close = ")"; }
    else if (starts(s, "wsh(") || starts(s, "sh(") || starts(s, "multi(") || starts(s, "sortedmulti("))
        return fail(o, "This looks like a multisig or script wallet. This version watches single-key wallets only: wpkh, tr, sh(wpkh) and pkh.");
    else if (starts(s, "combo(") || starts(s, "addr(") || starts(s, "raw(") || starts(s, "pk("))
        return fail(o, "That descriptor type is not supported. Use wpkh, tr, sh(wpkh) or pkh with an extended public key.");
    else o->bare = true;

    if (!o->bare) {
        size_t il = strlen(inner), cl = strlen(close);
        if (il < cl || strcmp(inner + il - cl, close) != 0)
            return fail(o, "The brackets do not close properly. Part of the descriptor may have been cut off when copying.");
        inner[il - cl] = 0;
        if (script == SCRIPT_TR && strchr(inner, ','))
            return fail(o, "Taproot descriptors with a script tree are not supported, only single-key tr().");
    }

    char *key = inner;
    if (*key == '[') {
        char *end = strchr(key, ']');
        if (!end) return fail(o, "The key origin in square brackets is not closed.");
        key = end + 1;
    }
    size_t klen = strspn(key, B58);
    char *path = key + klen;
    if (klen < 4 || !strchr("xyztuvYZUV", key[0]) || strncmp(key + 1, "pub", 3) != 0)
        return fail(o, "No extended public key found. A descriptor looks like wpkh([fingerprint/84h/0h/0h]xpub.../<0;1>/*).");
    if (klen != 111) {
        char m[120];
        snprintf(m, sizeof m, "That key is %d characters long and an extended public key has 111. Check nothing was lost when copying.", (int)klen);
        return fail(o, m);
    }
    char lead = key[0];
    o->testnet = strchr("tuvUV", lead) != NULL;

    if (o->bare) {
        if (lead == 'z' || lead == 'v') script = SCRIPT_WPKH;
        else if (lead == 'y' || lead == 'u') script = SCRIPT_SH_WPKH;
        else {
            o->needs_script = true;
            const char *h = script_hint ? script_hint : "wpkh";
            script = !strcmp(h, "tr") ? SCRIPT_TR : !strcmp(h, "sh-wpkh") ? SCRIPT_SH_WPKH : !strcmp(h, "pkh") ? SCRIPT_PKH : SCRIPT_WPKH;
        }
        if (*path && strcmp(path, "/<0;1>/*") != 0 && strcmp(path, "/0/*") != 0)
            return fail(o, "Remove everything after the key, or paste the full descriptor instead.");
        o->both_chains = true;
    } else {
        if (!strcmp(path, "/<0;1>/*")) o->both_chains = true;
        else if (!strcmp(path, "/0/*")) o->both_chains = false;
        else if (!strcmp(path, "/1/*")) o->change_only = true;
        else if (!*path) return fail(o, "This describes a single key, so it covers one address. Add /<0;1>/* after the key to watch the whole wallet.");
        else return fail(o, "The path after the key is not one this device understands. It should end in /<0;1>/* or /0/*.");
    }
    o->script = (script_t)script;

    char keystr[112];
    memcpy(keystr, key, 111);
    keystr[111] = 0;
    uint8_t rawkey[82], chk[32];
    if (!b58_decode(keystr, rawkey, sizeof rawkey)) return fail(o, "The extended public key has characters that do not belong in one.");
    sha256d(rawkey, 78, chk);
    if (memcmp(chk, rawkey + 78, 4) != 0) return fail(o, "The extended public key is damaged (its built-in check fails). Copy it again.");
    if (rawkey[45] != 2 && rawkey[45] != 3) return fail(o, "That is not a public key.");
    memcpy(o->chaincode, rawkey + 13, 32);
    memcpy(o->pubkey, rawkey + 45, 33);

    if (!o->bare) {
        char calc[9];
        if (descsum(body, calc)) {
            if (given[0] && strcmp(given, calc) != 0)
                return fail(o, "The checksum after # does not match. A character is probably wrong or missing; copy the descriptor again.");
            strcpy(o->checksum, calc);
        }
    }
    o->ok = true;
    return true;
}

/* ---------- BIP32 public derivation ---------- */
static bool ckd_pub(const uint8_t kpar[33], const uint8_t cpar[32], uint32_t i, uint8_t kout[33], uint8_t cout[32])
{
    uint8_t data[37], I[64];
    memcpy(data, kpar, 33);
    data[33] = i >> 24; data[34] = i >> 16; data[35] = i >> 8; data[36] = i;
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA512), cpar, 32, data, 37, I) != 0) return false;

    mbedtls_mpi il, one;
    mbedtls_ecp_point P, R;
    mbedtls_mpi_init(&il); mbedtls_mpi_init(&one);
    mbedtls_ecp_point_init(&P); mbedtls_ecp_point_init(&R);
    size_t olen = 0;
    int rc = mbedtls_mpi_read_binary(&il, I, 32);
    if (!rc) rc = mbedtls_mpi_lset(&one, 1);
    if (!rc) rc = mbedtls_ecp_point_read_binary(&s_grp, &P, kpar, 33);
    if (!rc) rc = mbedtls_ecp_muladd(&s_grp, &R, &il, &s_grp.G, &one, &P);
    if (!rc) rc = mbedtls_ecp_point_write_binary(&s_grp, &R, MBEDTLS_ECP_PF_COMPRESSED, &olen, kout, 33);
    mbedtls_mpi_free(&il); mbedtls_mpi_free(&one);
    mbedtls_ecp_point_free(&P); mbedtls_ecp_point_free(&R);
    memcpy(cout, I + 32, 32);
    return rc == 0 && olen == 33;
}

// BIP341 key-path output key for an internal key with no script tree (BIP86).
static bool taproot_output_x(const uint8_t pub[33], uint8_t outx[32])
{
    uint8_t even[33], t[32], q[33];
    even[0] = 2;
    memcpy(even + 1, pub + 1, 32);
    tagged_hash("TapTweak", pub + 1, 32, t);

    mbedtls_mpi tw, one;
    mbedtls_ecp_point P, Q;
    mbedtls_mpi_init(&tw); mbedtls_mpi_init(&one);
    mbedtls_ecp_point_init(&P); mbedtls_ecp_point_init(&Q);
    size_t olen = 0;
    int rc = mbedtls_mpi_read_binary(&tw, t, 32);
    if (!rc) rc = mbedtls_mpi_lset(&one, 1);
    if (!rc) rc = mbedtls_ecp_point_read_binary(&s_grp, &P, even, 33);
    if (!rc) rc = mbedtls_ecp_muladd(&s_grp, &Q, &tw, &s_grp.G, &one, &P);
    if (!rc) rc = mbedtls_ecp_point_write_binary(&s_grp, &Q, MBEDTLS_ECP_PF_COMPRESSED, &olen, q, 33);
    mbedtls_mpi_free(&tw); mbedtls_mpi_free(&one);
    mbedtls_ecp_point_free(&P); mbedtls_ecp_point_free(&Q);
    if (rc || olen != 33) return false;
    memcpy(outx, q + 1, 32);
    return true;
}

bool wallet_address(wallet_desc_t *w, int chain, uint32_t idx, char *out, size_t outlen)
{
    if (!w->ok || chain < 0 || chain > 1) return false;
    bool ok = false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (!w->chain_ready[chain])
        w->chain_ready[chain] = ckd_pub(w->pubkey, w->chaincode, (uint32_t)chain, w->chain_pub[chain], w->chain_cc[chain]);
    uint8_t pub[33], cc[32];
    if (w->chain_ready[chain] && ckd_pub(w->chain_pub[chain], w->chain_cc[chain], idx, pub, cc)) {
        uint8_t h[20];
        const char *hrp = w->testnet ? "tb" : "bc";
        ok = true;
        switch (w->script) {
        case SCRIPT_WPKH:
            hash160(pub, 33, h);
            segwit_address(hrp, 0, h, 20, out, outlen);
            break;
        case SCRIPT_PKH:
            hash160(pub, 33, h);
            b58check(w->testnet ? 0x6f : 0x00, h, out, outlen);
            break;
        case SCRIPT_SH_WPKH: {
            uint8_t redeem[22] = {0x00, 0x14};
            hash160(pub, 33, redeem + 2);
            hash160(redeem, 22, h);
            b58check(w->testnet ? 0xc4 : 0x05, h, out, outlen);
            break;
        }
        case SCRIPT_TR: {
            uint8_t x[32];
            ok = taproot_output_x(pub, x);
            if (ok) segwit_address(hrp, 1, x, 32, out, outlen);
            break;
        }
        }
    }
    xSemaphoreGive(s_mtx);
    return ok;
}

bool wallet_pubkey(wallet_desc_t *w, int chain, uint32_t idx, uint8_t pub[33])
{
    if (!w->ok || chain < 0 || chain > 1) return false;
    uint8_t cc[32];
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (!w->chain_ready[chain])
        w->chain_ready[chain] = ckd_pub(w->pubkey, w->chaincode, (uint32_t)chain, w->chain_pub[chain], w->chain_cc[chain]);
    bool ok = w->chain_ready[chain] && ckd_pub(w->chain_pub[chain], w->chain_cc[chain], idx, pub, cc);
    xSemaphoreGive(s_mtx);
    return ok;
}

bool xpub_standard(const char *key, char *out, size_t outlen)
{
    size_t n = strspn(key, B58);
    if (n != 111 || outlen < 112) return false;
    char k[112];
    memcpy(k, key, 111);
    k[111] = 0;
    uint8_t raw[82], chk[32];
    if (!b58_decode(k, raw, sizeof raw)) return false;
    sha256d(raw, 78, chk);
    if (memcmp(chk, raw + 78, 4) != 0) return false;
    bool test = strchr("tuvUV", key[0]) != NULL;
    static const uint8_t XPUB[4] = { 0x04, 0x88, 0xb2, 0x1e }, TPUB[4] = { 0x04, 0x35, 0x87, 0xcf };
    memcpy(raw, test ? TPUB : XPUB, 4);
    sha256d(raw, 78, chk);
    memcpy(raw + 78, chk, 4);
    b58_encode(raw, 82, out, outlen);
    return true;
}

/* ---------- self-test against published BIP84/86/49/44 vectors ---------- */
static bool check_vec(const char *desc, int chain, int idx, const char *expect)
{
    static wallet_desc_t w;
    char addr[96] = "";
    if (!desc_parse(desc, "wpkh", &w)) { pb_log("selftest: parse failed: %.60s", w.error); return false; }
    wallet_address(&w, chain, idx, addr, sizeof addr);
    bool ok = strcmp(addr, expect) == 0;
    if (!ok) pb_log("selftest: %s /%d/%d got %s", script_name(w.script), chain, idx, addr);
    return ok;
}

bool btc_selftest(void)
{
    bool wpkh =
        check_vec("wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyh", 0, 0, "bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu") &&
        check_vec("wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)", 0, 1, "bc1qnjg0jd8228aq7egyzacy8cys3knf9xvrerkf9g") &&
        check_vec("xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V", 1, 0, "bc1q8c6fshw2dlwun7ekn9qwf37cu2rn755upcp6el");
    bool tr = check_vec("tr(xpub6BgBgsespWvERF3LHQu6CnqdvfEvtMcQjYrcRzx53QJjSxarj2afYWcLteoGVky7D3UKDP9QyrLprQ3VCECoY49yfdDEHGCtMMj92pReUsQ/<0;1>/*)", 0, 0, "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr");
    bool sh = check_vec("sh(wpkh(xpub6C6nQwHaWbSrzs5tZ1q7m5R9cPK9eYpNMFesiXsYrgc1P8bvLLAet9JfHjYXKjToD8cBRswJXXbbFpXgwsswVPAZzKMa1jUp2kVkGVUaJa7/0/*))", 0, 0, "37VucYSaXLCAsxYyAPfbSi9eh4iEcbShgf");
    bool pkh = check_vec("pkh(xpub6BosfCnifzxcFwrSzQiqu2DBVTshkCXacvNsWGYJVVhhawA7d4R5WSWGFNbi8Aw6ZRc1brxMyWMzG3DSSSSoekkudhUd9yLb6qx39T9nMdj/0/*)", 0, 0, "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA");
    pb_log("selftest: wpkh %s, tr %s, sh-wpkh %s, pkh %s", wpkh ? "ok" : "FAIL", tr ? "ok" : "FAIL", sh ? "ok" : "FAIL", pkh ? "ok" : "FAIL");
    return wpkh && tr && sh && pkh;
}
