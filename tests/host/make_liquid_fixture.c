// Builds the Liquid wallet the host tests scan: real Elements transactions whose outputs are blinded to a
// test ct(slip77(...),elwpkh(...)) wallet the way Elements' BlindTransaction does (the same method as the
// round trip in tests/liquid/test_liquid.c), and writes them, with what a node's scantxoutset would say
// about each coin, as JSON for mock_elements.py. Public test keys only (ELIP-150's xpub and SLIP-77 key).
// Usage: make_liquid_fixture OUT.json
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "liquid.h"
#include "btc.h"
#include "secp256k1.h"
#include "secp256k1_ecdh.h"
#include "secp256k1_generator.h"
#include "secp256k1_rangeproof.h"
#include "mbedtls/sha256.h"

#define WALLET "ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh([00000000/84h/1776h/0h]" \
               "xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH/<0;1>/*))"
// USDt on Liquid, display order: an asset that is not L-BTC
#define OTHER_ASSET "ce091c998b83c78bb71a632313ba3760f1763d9cfcffae02258ffa9865a37bd2"

static secp256k1_context *ctx;

typedef struct {
    uint8_t asset[33], value[33], nonce[33];
    uint8_t script[40];
    size_t script_len;
    uint8_t proof[5134];
    size_t proof_len;
    bool expl;
    uint64_t expl_value;
} out_t;

static void sha256(const uint8_t *d, size_t n, uint8_t o[32]) { mbedtls_sha256(d, n, o, 0); }
static void hex(const uint8_t *b, size_t n, char *o) { for (size_t i = 0; i < n; i++) sprintf(o + 2 * i, "%02x", b[i]); o[2 * n] = 0; }
static void unhex(const char *h, uint8_t *o) { for (size_t i = 0; h[2 * i]; i++) sscanf(h + 2 * i, "%2hhx", &o[i]); }

// As Elements src/blind.cpp: blinded generator, Pedersen commitment, ephemeral key in the nonce field,
// nonce = SHA256(ECDH), range proof (min 1, exponent 0, 52 bits) with message asset || abf, committing to the script.
static int blind(uint64_t value, const uint8_t asset_internal[32], const liquid_addr_t *to, uint8_t seed, out_t *b)
{
    uint8_t abf[32], vbf[32], eph[32], nonce[32], msg[64], shared[32];
    for (int i = 0; i < 32; i++) { abf[i] = (uint8_t)(seed + 3 * i); vbf[i] = (uint8_t)(seed * 7 + i); eph[i] = (uint8_t)(seed ^ (5 * i + 1)); }
    abf[0] = vbf[0] = eph[0] = 0x11;
    secp256k1_generator gen;
    secp256k1_pedersen_commitment com;
    secp256k1_pubkey ephpub, recv;
    size_t l = 33;
    if (!secp256k1_generator_generate_blinded(ctx, &gen, asset_internal, abf)) return 0;
    secp256k1_generator_serialize(ctx, b->asset, &gen);
    if (!secp256k1_pedersen_commit(ctx, &com, vbf, value, &gen)) return 0;
    secp256k1_pedersen_commitment_serialize(ctx, b->value, &com);
    if (!secp256k1_ec_pubkey_create(ctx, &ephpub, eph)) return 0;
    secp256k1_ec_pubkey_serialize(ctx, b->nonce, &l, &ephpub, SECP256K1_EC_COMPRESSED);
    if (!secp256k1_ec_pubkey_parse(ctx, &recv, to->blinding_pub, 33)) return 0;
    if (!secp256k1_ecdh(ctx, shared, &recv, eph, NULL, NULL)) return 0;
    sha256(shared, 32, nonce);
    memcpy(msg, asset_internal, 32);
    memcpy(msg + 32, abf, 32);
    memcpy(b->script, to->script, to->script_len);
    b->script_len = to->script_len;
    b->proof_len = sizeof b->proof;
    return secp256k1_rangeproof_sign(ctx, b->proof, &b->proof_len, 1, &com, vbf, nonce, 0, 52, value, msg, 64, b->script, b->script_len, &gen);
}

static size_t varint(uint8_t *p, size_t n)
{
    if (n < 0xfd) { p[0] = (uint8_t)n; return 1; }
    p[0] = 0xfd; p[1] = n & 0xff; p[2] = (n >> 8) & 0xff; return 3;
}

// One input (unique per seed), the outputs, and an explicit fee output.
static size_t build_tx(uint8_t *tx, out_t *outs, int n, uint8_t seed)
{
    static const uint8_t LBTC_INTERNAL[32] = { 0x6d, 0x52, 0x1c, 0x38, 0xec, 0x1e, 0xa1, 0x57, 0x34, 0xae, 0x22, 0xb7, 0xc4, 0x60, 0x64, 0x41,
                                              0x28, 0x29, 0xc0, 0xd0, 0x57, 0x9f, 0x0a, 0x71, 0x3d, 0x1c, 0x04, 0xed, 0xe9, 0x79, 0x02, 0x6f };
    size_t p = 0;
    tx[p++] = 2; tx[p++] = 0; tx[p++] = 0; tx[p++] = 0;
    tx[p++] = 1;
    p += varint(tx + p, 1);
    for (int i = 0; i < 32; i++) tx[p++] = (uint8_t)(seed * 31 + i);
    tx[p++] = 0; tx[p++] = 0; tx[p++] = 0; tx[p++] = 0;
    tx[p++] = 0;
    memset(tx + p, 0xfd, 4); p += 4;
    p += varint(tx + p, (size_t)n + 1);
    for (int i = 0; i < n; i++) {
        if (outs[i].expl) {
            tx[p++] = 1; memcpy(tx + p, LBTC_INTERNAL, 32); p += 32;
            tx[p++] = 1; for (int k = 7; k >= 0; k--) tx[p++] = (uint8_t)(outs[i].expl_value >> (8 * k));
            tx[p++] = 0;
        } else {
            memcpy(tx + p, outs[i].asset, 33); p += 33;
            memcpy(tx + p, outs[i].value, 33); p += 33;
            memcpy(tx + p, outs[i].nonce, 33); p += 33;
        }
        p += varint(tx + p, outs[i].script_len);
        memcpy(tx + p, outs[i].script, outs[i].script_len); p += outs[i].script_len;
    }
    tx[p++] = 1; memcpy(tx + p, LBTC_INTERNAL, 32); p += 32;
    tx[p++] = 1; memset(tx + p, 0, 8); tx[p + 7] = 26; p += 8;
    tx[p++] = 0; tx[p++] = 0;
    memset(tx + p, 0, 4); p += 4;
    tx[p++] = 0; tx[p++] = 0; tx[p++] = 2; tx[p++] = 1; tx[p++] = 0xaa; tx[p++] = 1; tx[p++] = 0xbb; tx[p++] = 0;
    for (int i = 0; i < n; i++) {
        if (outs[i].expl) { tx[p++] = 0; tx[p++] = 0; continue; }
        tx[p++] = 3; tx[p++] = 1; tx[p++] = 2; tx[p++] = 3;
        p += varint(tx + p, outs[i].proof_len);
        memcpy(tx + p, outs[i].proof, outs[i].proof_len); p += outs[i].proof_len;
    }
    tx[p++] = 0; tx[p++] = 0;
    return p;
}

static liquid_desc_t d;
static FILE *f;
static int ncoins;

// One coin of the wallet: an output paying (chain, idx), in its own transaction (or sharing one).
typedef struct { const char *name; int chain; uint32_t idx; uint64_t value; bool other, expl; int height; const char *tag; } spec_t;

static void emit(const spec_t *s, const uint8_t *tx, size_t len, uint32_t vout, const out_t *o)
{
    liquid_tx_info_t info;
    if (liquid_tx_output(tx, len, vout, &info, NULL) != LIQUID_OK) { fprintf(stderr, "bad tx for %s\n", s->name); exit(1); }
    char txid[65], spk[90], *txhex = malloc(len * 2 + 1), pub[67], a[67], v[67];
    liquid_hex32(info.txid, txid);
    hex(o->script, o->script_len, spk);
    hex(tx, len, txhex);
    uint8_t pk[33];
    wallet_pubkey(&d.key, s->chain, s->idx, pk);
    hex(pk, 33, pub);
    fprintf(f, "%s\n  {\"name\":\"%s\",\"txid\":\"%s\",\"vout\":%u,\"chain\":%d,\"index\":%u,\"height\":%d,\"script\":\"%s\",\"pub\":\"%s\",",
            ncoins++ ? "," : "", s->name, txid, vout, s->chain, s->idx, s->height, spk, pub);
    if (s->expl) fprintf(f, "\"explicit\":true,\"value\":%llu,\"asset\":\"6f0279e9ed041c3d710a9f57d0c02928416460c4b722ae3457a11eec381c526d\",",
                         (unsigned long long)s->value);
    else {
        hex(o->asset, 33, a);
        hex(o->value, 33, v);
        fprintf(f, "\"explicit\":false,\"value\":%llu,\"valuecommitment\":\"%s\",\"assetcommitment\":\"%s\",", (unsigned long long)s->value, v, a);
    }
    fprintf(f, "\"lbtc\":%s,\"tag\":\"%s\",\"tx\":\"%s\"}", s->other ? "false" : "true", s->tag, txhex);
    free(txhex);
}

int main(int argc, char **argv)
{
    btc_init();
    liquid_init();
    ctx = secp256k1_context_create(SECP256K1_CONTEXT_NONE);
    if (!liquid_desc_parse(WALLET, false, &d)) { fprintf(stderr, "parse: %s\n", d.error); return 1; }
    f = fopen(argc > 1 ? argv[1] : "liquid_fixture.json", "w");
    uint8_t lbtc[32], other[32], tmp[32];
    memcpy(tmp, LIQUID_LBTC_ASSET, 32);
    for (int i = 0; i < 32; i++) lbtc[i] = tmp[31 - i];
    unhex(OTHER_ASSET, tmp);
    for (int i = 0; i < 32; i++) other[i] = tmp[31 - i];
    fprintf(f, "{\"descriptor\":\"%s#%s\",\"coins\":[", WALLET, d.checksum);
    static const spec_t specs[] = {
        { "receive0", 0, 0, 150000, false, false, 3000100, "" },
        { "receive3", 0, 3, 2500000, false, false, 3000200, "" },
        { "change1-usdt", 1, 1, 1000000, true, false, 3000200, "" },          // same transaction as receive3
        { "receive5", 0, 5, 77000, false, false, 3000200, "" },               // same block, another transaction
        { "change2-explicit", 1, 2, 40000, false, true, 3000300, "" },
        { "receive850", 0, 850, 5000, false, false, 3000400, "" },             // near the end of the first window
        { "receive1500", 0, 1500, 6000, false, false, 3000500, "" },           // only seen once the window widens
        { "receive9-corrupt", 0, 9, 33333, false, false, 3000600, "corrupt" },
        { "receive11-big", 0, 11, 44444, false, false, 3000700, "big" },
        { "receive12-pruned", 0, 12, 55555, false, false, 3000800, "pruned" },
        { "receive13-later", 0, 13, 12000, false, false, 3000900, "later" },  // arrives in a later block
    };
    int n = sizeof specs / sizeof specs[0];
    static uint8_t tx[40000];
    for (int i = 0; i < n; i++) {
        const spec_t *s = &specs[i];
        liquid_addr_t a;
        liquid_address(&d, s->chain, s->idx, &a);
        static out_t outs[2];
        memset(outs, 0, sizeof outs);
        int no = 1;
        if (s->expl) { outs[0].expl = true; outs[0].expl_value = s->value; memcpy(outs[0].script, a.script, a.script_len); outs[0].script_len = a.script_len; }
        else if (!blind(s->value, s->other ? other : lbtc, &a, (uint8_t)(i + 1), &outs[0])) { fprintf(stderr, "blind %s\n", s->name); return 1; }
        if (!strcmp(s->name, "receive3")) {
            // the USDt output to change #1 rides in the same transaction, as output 1
            liquid_addr_t a2;
            liquid_address(&d, 1, 1, &a2);
            blind(1000000, other, &a2, 99, &outs[1]);
            no = 2;
        }
        if (!strcmp(s->name, "change1-usdt")) continue;                       // written with receive3
        size_t len = build_tx(tx, outs, no, (uint8_t)(i + 1));
        if (!strcmp(s->tag, "corrupt")) {
            // flip one byte inside the range proof: the witness is not part of the txid, so only unblinding notices
            size_t at = len - 2 - outs[0].proof_len / 2;
            tx[at] ^= 0x40;
        }
        emit(s, tx, len, 0, &outs[0]);
        if (no == 2) emit(&specs[i + 1], tx, len, 1, &outs[1]);
    }
    fprintf(f, "\n]}\n");
    fclose(f);
    fprintf(stderr, "liquid fixture: %d coins\n", ncoins);
    return 0;
}
