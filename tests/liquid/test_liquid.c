// Host tests for main/liquid.c (compiled in here, so its static helpers can be tested too) against
// published vectors, real Liquid mainnet transactions and an Elements-style blinding round trip.
// Build and run with tests/liquid/run.sh.
#include "../../main/liquid.c"
#include "ref_vectors.h"
#include <stdlib.h>
#include <dirent.h>
#include <time.h>
#include <pthread.h>

extern int g_log_quiet;
static int s_fail, s_pass;

#define CHECK(cond, ...) do { if (cond) { s_pass++; } else { s_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static size_t unhex(const char *h, uint8_t *out, size_t cap)
{
    size_t n = liquid_hex_decode(h, strlen(h), out, cap);
    if (!n && *h) { printf("bad hex in test: %.40s\n", h); exit(2); }
    return n;
}

static bool eq_hex(const uint8_t *b, size_t n, const char *hex)
{
    uint8_t t[128];
    size_t m = unhex(hex, t, sizeof t);
    return m == n && memcmp(t, b, n) == 0;
}

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* ---------- 1. descriptors ---------- */
#define XPUB_ELIP "xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH"
#define SLIP "slip77(" REF_MASTER ")"

static void expect_reject(const char *desc, bool allow_single, const char *why, const char *must_contain)
{
    static liquid_desc_t d;
    bool ok = liquid_desc_parse(desc, allow_single, &d);
    CHECK(!ok && d.error[0], "accepted %s: %.90s", why, desc);
    if (!ok && must_contain) CHECK(strstr(d.error, must_contain) != NULL, "%s: message \"%s\" lacks \"%s\"", why, d.error, must_contain);
    if (!ok) printf("  rejected (%s): %s\n", why, d.error);
    bool zero = true;
    for (int i = 0; i < 32; i++) if (d.master_blinding_key[i]) zero = false;
    CHECK(zero, "%s: master key left in a failed parse", why);
}

static void check_addr(liquid_desc_t *d, int chain, uint32_t idx, const char *spk, const char *addr, const char *conf, const char *what)
{
    liquid_addr_t a;
    bool ok = liquid_address(d, chain, idx, &a);
    CHECK(ok, "%s: liquid_address failed", what);
    if (!ok) return;
    CHECK(eq_hex(a.script, a.script_len, spk), "%s: script mismatch", what);
    CHECK(!strcmp(a.address, addr), "%s: address %s, want %s", what, a.address, addr);
    CHECK(!strcmp(a.confidential, conf), "%s: confidential %s, want %s", what, a.confidential, conf);
    // The blinding pubkey must be the one for the private key, and the private key HMAC(master, spk).
    uint8_t priv[32], pub[33];
    liquid_blinding_key(d->master_blinding_key, a.script, a.script_len, priv, pub);
    CHECK(!memcmp(priv, a.blinding_priv, 32) && !memcmp(pub, a.blinding_pub, 33), "%s: blinding key pair mismatch", what);
}

static void test_descriptors(void)
{
    printf("== descriptors and addresses\n");
    static liquid_desc_t d;
    // ELIP-150 valid descriptors 6 and 7 (slip77, single key).
    const char *v6 = "ct(" SLIP ",elwpkh(" XPUB_ELIP "))";
    const char *v7 = "ct(" SLIP ",elsh(wpkh(" XPUB_ELIP ")))";
    CHECK(liquid_desc_parse("ct(" SLIP ",elwpkh(" XPUB_ELIP "))#545pl285", true, &d), "ELIP-150 v6: %s", d.error);
    CHECK(d.single_key && d.script == LIQUID_ELWPKH && !strcmp(d.checksum, "545pl285"), "v6 flags");
    CHECK(eq_hex(d.master_blinding_key, 32, REF_MASTER), "v6 master key");
    check_addr(&d, 0, 0, REF_ELIP6_SPK, "ex1qtfsllr4h4t9rqyxmjl4a5asjzcgt0qyktcafre",
               "lq1qqdx5wnttttzulcs6ujlg9pfts6mp3r4sdwg5ekdej566n5wxzk88vknpl78t02k2xqgdh9ltmfmpy9ssk7qfvr33xa22hpw23", "ELIP-150 v6");
    liquid_addr_t a;
    CHECK(liquid_address(&d, 0, 0, &a) && eq_hex(a.blinding_pub, 33, REF_ELIP6_BLINDPUB), "v6 blinding pubkey");
    CHECK(!liquid_address(&d, 0, 1, &a) && !liquid_address(&d, 1, 0, &a), "single key: only 0/0 exists");
    CHECK(liquid_desc_parse(v6, true, &d) && !strcmp(d.checksum, "545pl285"), "v6 checksum computed: %s", d.checksum);
    CHECK(liquid_desc_parse("ct(" SLIP ",elsh(wpkh(" XPUB_ELIP ")))#m30vswxr", true, &d), "ELIP-150 v7: %s", d.error);
    CHECK(d.script == LIQUID_ELSH_WPKH, "v7 script");
    check_addr(&d, 0, 0, REF_ELIP7_SPK, "Gq6kpy2HiNgsyQVpBsuBKAPRFiir23qKro",
               "VJLFGQ17aGa3WSVEVyxzDktD9SFixJjfSmqVq8xaWmR9X6gFbiF95KFwKA41PBhu3jNTxJFKTUphHL8J", "ELIP-150 v7");
    CHECK(liquid_address(&d, 0, 0, &a) && eq_hex(a.blinding_pub, 33, REF_ELIP7_BLINDPUB), "v7 blinding pubkey");
    CHECK(liquid_desc_parse(v7, true, &d) && !strcmp(d.checksum, "m30vswxr"), "v7 checksum computed: %s", d.checksum);
    // Whitespace and line breaks from copy and paste are ignored.
    CHECK(liquid_desc_parse("  ct(slip77(" REF_MASTER "),\n elwpkh(" XPUB_ELIP "))#545pl285 \n", true, &d), "whitespace: %s", d.error);
    CHECK(liquid_is_ct_descriptor("  ct(slip77(") && !liquid_is_ct_descriptor("wpkh(") && !liquid_is_ct_descriptor(NULL), "liquid_is_ct_descriptor");

    // Ranged descriptors with origin, multipath, /0/* and /1/*, built on the BIP84 / BIP49 vector xpubs.
    const char *r1 = "ct(" SLIP ",elwpkh([73c5da0a/84h/1776h/0h]" REF_BIP84_XPUB "/<0;1>/*))";
    CHECK(liquid_desc_parse(r1, false, &d), "ranged elwpkh: %s", d.error);
    CHECK(d.both_chains && !d.change_only && !d.single_key && !d.testnet, "ranged flags");
    char sum[9];
    strcpy(sum, d.checksum);
    check_addr(&d, 0, 0, REF_WPKH_R0_0_SPK, REF_WPKH_R0_0_ADDR, REF_WPKH_R0_0_CONF, "elwpkh 0/0");
    check_addr(&d, 0, 1, REF_WPKH_R0_1_SPK, REF_WPKH_R0_1_ADDR, REF_WPKH_R0_1_CONF, "elwpkh 0/1");
    check_addr(&d, 1, 0, REF_WPKH_R1_0_SPK, REF_WPKH_R1_0_ADDR, REF_WPKH_R1_0_CONF, "elwpkh 1/0");
    CHECK(liquid_address(&d, 0, 0, &a) && eq_hex(a.blinding_priv, 32, REF_WPKH_R0_0_PRIV), "elwpkh 0/0 blinding private key");
    CHECK(!liquid_address(&d, 2, 0, &a) && !liquid_address(&d, 0, 0x80000000UL, &a), "chain 2 and hardened index refused");
    char withsum[400];
    snprintf(withsum, sizeof withsum, "%s#%s", r1, sum);
    CHECK(liquid_desc_parse(withsum, false, &d), "ranged with its checksum: %s", d.error);
    withsum[strlen(withsum) - 1] ^= 1;
    expect_reject(withsum, false, "ranged, checksum one character off", "checksum");
    // Plain wpkh inside ct() gives the same wallet (libwally accepts it too).
    CHECK(liquid_desc_parse("ct(" SLIP ",wpkh(" REF_BIP84_XPUB "/0/*))", false, &d) && !d.both_chains, "wpkh inside ct: %s", d.error);
    check_addr(&d, 0, 1, REF_WPKH_R0_1_SPK, REF_WPKH_R0_1_ADDR, REF_WPKH_R0_1_CONF, "wpkh-in-ct 0/1");
    CHECK(liquid_desc_parse("ct(" SLIP ",elwpkh(" REF_BIP84_XPUB "/1/*))", false, &d) && d.change_only, "/1/*: %s", d.error);
    check_addr(&d, 1, 0, REF_WPKH_R1_0_SPK, REF_WPKH_R1_0_ADDR, REF_WPKH_R1_0_CONF, "change-only 1/0");
    const char *r2 = "ct(" SLIP ",elsh(wpkh([00000000/49h/1776h/0h]" REF_BIP49_XPUB "/0/*)))";
    CHECK(liquid_desc_parse(r2, false, &d), "ranged elsh(wpkh): %s", d.error);
    check_addr(&d, 0, 0, REF_SH_R0_0_SPK, REF_SH_R0_0_ADDR, REF_SH_R0_0_CONF, "elsh(wpkh) 0/0");
    // Liquid testnet prefixes for a tpub.
    CHECK(liquid_desc_parse("ct(" SLIP ",elwpkh(" REF_BIP84_TPUB "/<0;1>/*))", false, &d) && d.testnet, "tpub: %s", d.error);
    check_addr(&d, 0, 0, REF_WPKH_R0_0_SPK, REF_WPKH_R0_0_TEX, REF_WPKH_R0_0_TLQ, "testnet elwpkh 0/0");
    CHECK(liquid_desc_parse("ct(" SLIP ",elsh(wpkh(" REF_BIP49_TPUB "/0/*)))", false, &d) && d.testnet, "tpub elsh: %s", d.error);
    check_addr(&d, 0, 0, REF_SH_R0_0_SPK, REF_SH_R0_0_TADDR, REF_SH_R0_0_TCONF, "testnet elsh(wpkh) 0/0");

    printf("-- rejected shapes (messages as the user would see them):\n");
    // ELIP-150 invalid vectors 1-7.
    expect_reject("ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elsh(wpkh(03774eec7a3d550d18e9f89414152025b3b0ad6a342b19481f702d843cff06dfc4)))#xxxxxxxx", true, "ELIP-150 invalid 1", NULL);
    expect_reject("ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04,b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elsh(wpkh(03774eec7a3d550d18e9f89414152025b3b0ad6a342b19481f702d843cff06dfc4)))#qs64ccxw", true, "ELIP-150 invalid 2", "exactly one");
    expect_reject("ct(slip77,elsh(wpkh(03774eec7a3d550d18e9f89414152025b3b0ad6a342b19481f702d843cff06dfc4)))#8p3zmumf", true, "ELIP-150 invalid 3", "slip77");
    expect_reject("ct(elsh(wpkh(03774eec7a3d550d18e9f89414152025b3b0ad6a342b19481f702d843cff06dfc4)))#u9cwz9f3", true, "ELIP-150 invalid 4", NULL);
    expect_reject("ct(02dce16018bbbb8e36de7b394df5b5166e9adb7498be7d881a85a09aeecf76b623,02dce16018bbbb8e36de7b394df5b5166e9adb7498be7d881a85a09aeecf76b623,elwpkh(03774eec7a3d550d18e9f89414152025b3b0ad6a342b19481f702d843cff06dfc4))#cnsp2qsc", true, "ELIP-150 invalid 5", NULL);
    expect_reject("ct(pk(02dce16018bbbb8e36de7b394df5b5166e9adb7498be7d881a85a09aeecf76b623),elwpkh(03774eec7a3d550d18e9f89414152025b3b0ad6a342b19481f702d843cff06dfc4))#nvax6rau", true, "ELIP-150 invalid 6", NULL);
    expect_reject("ct(L3jXxwef3fpB7hcrFozcWgHeJCPSAFiZ1Ji2YJMPxceaGvy3PC1q,elwpkh(03774eec7a3d550d18e9f89414152025b3b0ad6a342b19481f702d843cff06dfc4))#gcy6hcfz", true, "ELIP-150 invalid 7", NULL);
    // Valid ELIP-150 shapes this device does not support.
    expect_reject("ct(xpub6ERApfZwUNrhLCkDtcHTcxd75RbzS1ed54G1LkBUHQVHQKqhMkhgbmJbZRkrgZw4koxb5JaHWkY4ALHY2grBGRjaDMzQLcgJvLJuZZvRcEL,elwpkh(" XPUB_ELIP "))#kt4e25qt", true, "ELIP-150 v2 xpub blinding key", "slip77");
    expect_reject("ct(02dce16018bbbb8e36de7b394df5b5166e9adb7498be7d881a85a09aeecf76b623,elwpkh(" XPUB_ELIP "))#x6sc2de2", true, "ELIP-150 v10 bare blinding key", "slip77");
    expect_reject("ct(xprv9s21ZrQH143K28NgQ7bHCF61hy9VzwquBZvpzTwXLsbmQLRJ6iV9k2hUBRt5qzmBaSpeMj5LdcsHaXJvM7iFEivPryRcL8irN7Na9p65UUb,elwpkh(" XPUB_ELIP "))#j95xktq7", true, "ELIP-150 view descriptor", "slip77");
    expect_reject("ct(c25deb86fa11e49d651d7eae27c220ef930fbd86ea023eebfa73e54875647963,elwpkh(021a8fb6bd5a653b021b98a2a785725b8ddacfe3687bc043aa7f4d25d3a48d40b5))#c2kx9zll", true, "ELIP-150 view descriptor 2", "slip77");
    expect_reject("ct(elip151,elwpkh(" REF_BIP84_XPUB "/<0;1>/*))", false, "elip151", "elip151");
    expect_reject("ct(slip77(" REF_MASTER "),elpkh(" XPUB_ELIP "))#hw2glz99", true, "ELIP-150 v5 elpkh", "elpkh");
    expect_reject("ct(slip77(" REF_MASTER "),eltr(" XPUB_ELIP "))#n3v4t5cs", true, "ELIP-150 v8 eltr", "Taproot");
    expect_reject("ct(slip77(" REF_MASTER "),elwsh(multi(2," REF_BIP84_XPUB "/0/*," REF_BIP49_XPUB "/0/*)))", false, "multisig elwsh", "multisig");
    expect_reject("ct(slip77(" REF_MASTER "),elsh(multi(1," REF_BIP84_XPUB "/0/*)))", false, "multisig elsh", "multisig");
    expect_reject("ct(slip77(" REF_MASTER "),elwpkh(03774eec7a3d550d18e9f89414152025b3b0ad6a342b19481f702d843cff06dfc4))", true, "single hex pubkey", "single public key");
    expect_reject(v6, false, "single key without allow_single_key", "/<0;1>/*");
    expect_reject("ct(slip77(" REF_MASTER "),elwpkh(" XPUB_ELIP "))#545pl286", true, "ELIP-150 v6 wrong checksum", "checksum");
    expect_reject("ct(slip77(" REF_MASTER "),elwpkh(" XPUB_ELIP "))#545pl28", true, "short checksum", "8 characters");
    expect_reject("ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a0),elwpkh(" REF_BIP84_XPUB "/0/*))", false, "63 hex digits", "64 hex");
    expect_reject("ct(slip77(" REF_MASTER "),elwpkh(" REF_BIP84_XPUB "/0/*)", false, "missing bracket", NULL);
    expect_reject("ct(slip77(" REF_MASTER "),elwpkh(xprv9s21ZrQH143K28NgQ7bHCF61hy9VzwquBZvpzTwXLsbmQLRJ6iV9k2hUBRt5qzmBaSpeMj5LdcsHaXJvM7iFEivPryRcL8irN7Na9p65UUb/0/*))", false, "private key", "private key");
    expect_reject("elwpkh(" REF_BIP84_XPUB "/<0;1>/*)", false, "no ct() wrapper", "ct(slip77(");
    expect_reject("wpkh(" REF_BIP84_XPUB "/<0;1>/*)", false, "Bitcoin descriptor", "ct(slip77(");
    expect_reject("ct(slip77(" REF_MASTER "),elwpkh(" REF_BIP84_XPUB "/0/0))", false, "fixed path", NULL);
    expect_reject("ct(slip77(" REF_MASTER "),elwpkh(xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6W/0/*))", false, "damaged xpub", "damaged");
    expect_reject("", false, "empty", "No wallet");
    char big[700];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = 0;
    memcpy(big, "ct(", 3);
    expect_reject(big, false, "700 characters", "too long");
}

/* ---------- 2. encoders and SLIP-77 against libwally / Trezor vectors ---------- */
static void test_encoders(void)
{
    printf("== address encoders and SLIP-77\n");
    uint8_t prog[40], pub[33], payload[80], h[20];
    char out[160];
    const char *progs[2] = { REF_WALLY_P2WPKH_PROG, REF_WALLY_P2WSH_PROG };
    const char *pubs[2] = { REF_WALLY_P2WPKH_PUB, REF_WALLY_P2WSH_PUB };
    const char *addrs[2] = { REF_WALLY_P2WPKH_ADDR, REF_WALLY_P2WSH_ADDR };
    const char *confs[2] = { REF_WALLY_P2WPKH_CONF, REF_WALLY_P2WSH_CONF };
    for (int i = 0; i < 2; i++) {
        size_t pl = unhex(progs[i], prog, sizeof prog);
        unhex(pubs[i], pub, sizeof pub);
        CHECK(segwit_v0_encode("ex", false, prog, pl, out, sizeof out) && !strcmp(out, addrs[i]), "bech32 %s", out);
        memcpy(payload, pub, 33);
        memcpy(payload + 33, prog, pl);
        CHECK(segwit_v0_encode("lq", true, payload, 33 + pl, out, sizeof out) && !strcmp(out, confs[i]), "blech32 %s", out);
        CHECK(!segwit_v0_encode("lq", true, payload, 33 + pl, out, 20), "blech32 refuses a short buffer");
    }
    unhex(REF_WALLY_P2PKH_HASH, h, sizeof h);
    unhex(REF_WALLY_P2PKH_PUB, pub, sizeof pub);
    payload[0] = 12; payload[1] = 57;
    memcpy(payload + 2, pub, 33);
    memcpy(payload + 35, h, 20);
    CHECK(b58check_encode(payload, 55, out, sizeof out) && !strcmp(out, REF_WALLY_P2PKH_CONF), "base58 confidential %s", out);

    uint8_t master[32], script[25], priv[32], bpub[33];
    unhex(REF_TREZOR_MASTER, master, sizeof master);
    size_t sl = unhex(REF_TREZOR_SCRIPT, script, sizeof script);
    CHECK(liquid_blinding_key(master, script, sl, priv, bpub) && eq_hex(bpub, 33, REF_TREZOR_BLINDPUB), "SLIP-77 Trezor vector");
    CHECK(liquid_blinding_key(master, script, sl, priv, NULL), "pub may be NULL");

    uint8_t b[8];
    CHECK(liquid_hex_decode("0aFf", 4, b, 8) == 2 && b[0] == 0x0a && b[1] == 0xff, "hex decode");
    CHECK(liquid_hex_decode("0a1", 3, b, 8) == 0 && liquid_hex_decode("zz", 2, b, 8) == 0 && liquid_hex_decode("0011", 4, b, 1) == 0, "hex decode errors");
    char inplace[] = "deadbeef";
    CHECK(liquid_hex_decode(inplace, 8, (uint8_t *)inplace, 8) == 4 && (uint8_t)inplace[0] == 0xde && (uint8_t)inplace[3] == 0xef, "hex decode in place");
}

/* ---------- 3. unblinding against libwally's vector ---------- */
static void test_unblind_vectors(void)
{
    printf("== unblinding (libwally-core vector)\n");
    liquid_tx_info_t info;
    liquid_txout_t o;
    liquid_unblinded_t u;
    CHECK(liquid_tx_output(LV_TX, sizeof LV_TX, 0, &info, &o) == LIQUID_OK, "parse vector tx");
    CHECK(!memcmp(info.txid, LV_TX_TXID, 32) && info.n_inputs == 1 && info.n_outputs == 2 && info.has_witness, "vector tx info");
    CHECK(o.range_proof_len == 2893 && o.nonce_len == 33 && o.script_len == 25 && o.surjection_proof_len == 0, "vector output fields");
    CHECK(liquid_unblind_txout(&o, LV_BLINDING_KEY, &u) == LIQUID_OK && u.value == 80000000 && u.confidential, "unblind: value %llu", (unsigned long long)u.value);
    char hx[65];
    liquid_hex32(u.asset, hx);
    CHECK(!strcmp(hx, "5ac9f65c0efcc4775e0baec4ec03abdde22473cd3cf33c0419ca290e0751b225"), "unblind asset %s", hx);
    CHECK(liquid_unblind_output(LV_TX, sizeof LV_TX, 1, NULL, &u) == LIQUID_OK && !u.confidential && u.value == 250 &&
          !memcmp(u.asset, LIQUID_LBTC_ASSET, 32), "explicit output");
    CHECK(liquid_unblind_output(LV_TX, sizeof LV_TX, 2, LV_BLINDING_KEY, &u) == LIQUID_ERR_NO_OUTPUT, "no output 2");
    CHECK(liquid_selftest(), "liquid_selftest()");

    // Wrong or invalid keys, corrupted fields.
    uint8_t k[32];
    memcpy(k, LV_BLINDING_KEY, 32); k[0] ^= 0x80;
    CHECK(liquid_unblind_txout(&o, k, &u) == LIQUID_ERR_NOT_OURS && u.value == 0, "wrong key");
    memset(k, 0, 32);
    CHECK(liquid_unblind_txout(&o, k, &u) == LIQUID_ERR_ARG, "zero key");
    memset(k, 0xff, 32);
    CHECK(liquid_unblind_txout(&o, k, &u) == LIQUID_ERR_ARG, "key above the group order");
    liquid_txout_t c = o;
    uint8_t nonce[33];
    memcpy(nonce, o.nonce, 33); nonce[0] = 0x04;
    c.nonce = nonce;
    CHECK(liquid_unblind_txout(&c, LV_BLINDING_KEY, &u) == LIQUID_ERR_UNSUPPORTED, "nonce prefix 04");
    memcpy(nonce, o.nonce, 33); nonce[5] ^= 1;
    liquid_err_t e = liquid_unblind_txout(&c, LV_BLINDING_KEY, &u);
    CHECK(e == LIQUID_ERR_NOT_OURS || e == LIQUID_ERR_BAD_PROOF, "nonce altered: %s", liquid_strerror(e));
    c = o; c.script_len--;
    CHECK(liquid_unblind_txout(&c, LV_BLINDING_KEY, &u) == LIQUID_ERR_NOT_OURS, "script altered (range proof commits to it)");
    c = o; c.range_proof_len--;
    CHECK(liquid_unblind_txout(&c, LV_BLINDING_KEY, &u) != LIQUID_OK, "range proof one byte short");
    uint8_t val[33];
    memcpy(val, o.value, 33); val[0] ^= 1;     // the other y: a valid but different commitment
    c = o; c.value = val;
    CHECK(liquid_unblind_txout(&c, LV_BLINDING_KEY, &u) == LIQUID_ERR_NOT_OURS, "value commitment altered");
    uint8_t ast[33];
    memcpy(ast, o.asset, 33); ast[0] ^= 1;
    c = o; c.asset = ast;
    CHECK(liquid_unblind_txout(&c, LV_BLINDING_KEY, &u) == LIQUID_ERR_NOT_OURS, "asset commitment altered");
    c = o; c.range_proof = NULL; c.range_proof_len = 0;
    CHECK(liquid_unblind_txout(&c, LV_BLINDING_KEY, &u) == LIQUID_ERR_BAD_PROOF, "no range proof");
}

/* ---------- 4. parser robustness ---------- */
static uint64_t s_rng = 0x9e3779b97f4a7c15ULL;
static uint64_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return s_rng; }

static void test_parser_robustness(const uint8_t *tx, size_t len, const char *name, bool try_unblind)
{
    // Every truncation must be rejected (the parser requires the data to end exactly at len).
    int bad = 0;
    for (size_t n = 0; n < len; n++) {
        uint8_t *cp = malloc(n ? n : 1);   // exact-size copy so AddressSanitizer catches any overread
        memcpy(cp, tx, n);
        liquid_txout_t o;
        liquid_tx_info_t i;
        if (liquid_tx_output(cp, n, 0, &i, &o) == LIQUID_OK) bad++;
        free(cp);
    }
    CHECK(bad == 0, "%s: %d truncations accepted", name, bad);
    // Random byte changes: must never crash or read outside the buffer; when it still parses, the
    // fields must lie inside the buffer.
    int parsed = 0, unblinded = 0;
    for (int it = 0; it < 3000; it++) {
        uint8_t *cp = malloc(len);
        memcpy(cp, tx, len);
        int flips = 1 + (int)(rnd() % 3);
        for (int f = 0; f < flips; f++) {
            size_t pos = rnd() % len;
            // bias towards the structure-heavy first bytes and the lengths
            if (rnd() & 1) pos = rnd() % (len < 400 ? len : 400);
            cp[pos] = (uint8_t)rnd();
        }
        liquid_tx_info_t i;
        liquid_txout_t o;
        uint32_t vout = (uint32_t)(rnd() % 4);
        if (liquid_tx_output(cp, len, vout, &i, &o) == LIQUID_OK) {
            parsed++;
            const uint8_t *e = cp + len;
            bool inside = o.asset >= cp && o.asset + o.asset_len <= e && o.value >= cp && o.value + o.value_len <= e &&
                          o.nonce >= cp && o.nonce + o.nonce_len <= e && (!o.script_len || (o.script >= cp && o.script + o.script_len <= e)) &&
                          (!o.range_proof_len || (o.range_proof >= cp && o.range_proof + o.range_proof_len <= e));
            CHECK(inside, "%s: field outside buffer after mutation %d", name, it);
            if (try_unblind && it % 25 == 0) {
                liquid_unblinded_t u;
                if (liquid_unblind_txout(&o, LV_BLINDING_KEY, &u) == LIQUID_OK) unblinded++;
            }
        }
        free(cp);
    }
    printf("  %s: %zu truncations rejected; 3000 mutations, %d still parsed, %d of the tried ones still unblinded\n",
           name, len, parsed, unblinded);
}

/* ---------- 5. real mainnet transactions ---------- */
static bool read_file(const char *path, char **buf, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *buf = malloc((size_t)n + 1);
    *len = fread(*buf, 1, (size_t)n, f);
    (*buf)[*len] = 0;
    fclose(f);
    return true;
}

static int s_real_txs, s_real_outputs, s_real_proofs;

static void test_real_tx(const char *datadir, const char *expdir, const char *txid)
{
    char path[1024];
    char *hex, *exp;
    size_t hl, el;
    snprintf(path, sizeof path, "%s/%s.hex", datadir, txid);
    if (!read_file(path, &hex, &hl)) { CHECK(0, "missing %s", path); return; }
    snprintf(path, sizeof path, "%s/%s.exp", expdir, txid);
    if (!read_file(path, &exp, &el)) { CHECK(0, "missing %s", path); return; }
    while (hl && (hex[hl - 1] == '\n' || hex[hl - 1] == '\r')) hl--;
    // Decode in place, as the firmware would with an RPC response buffer.
    size_t len = liquid_hex_decode(hex, hl, (uint8_t *)hex, hl);
    uint8_t *tx = malloc(len);          // exact-size copy for AddressSanitizer
    memcpy(tx, hex, len);
    free(hex);

    char etxid[80], kinds[64];
    size_t esize, eweight;
    unsigned enin, enout;
    char *line = strtok(exp, "\n");
    sscanf(line, "tx %79s %zu %zu %u %u %63s", etxid, &esize, &eweight, &enin, &enout, kinds);
    liquid_tx_info_t info;
    CHECK(liquid_tx_output(tx, len, 0, &info, NULL) == LIQUID_OK, "%s: parse", txid);
    char got[65];
    liquid_hex32(info.txid, got);
    CHECK(!strcmp(got, etxid), "%s: txid %s", txid, got);
    CHECK(info.size == esize && info.size == len, "%s: size %zu vs %zu", txid, info.size, esize);
    CHECK(3 * info.base_size + info.size == eweight, "%s: weight %zu vs %zu", txid, 3 * info.base_size + info.size, eweight);
    CHECK(info.n_inputs == enin && info.n_outputs == enout, "%s: counts %u/%u vs %u/%u", txid, info.n_inputs, info.n_outputs, enin, enout);

    int confidential = 0, verified = 0;
    double rewind_ms = 0;
    while ((line = strtok(NULL, "\n"))) {
        unsigned idx;
        char spk[20000], kind[8], a[80], b[80];
        if (sscanf(line, "out %u %19999s %7s %79s %79s", &idx, spk, kind, a, b) != 5) continue;
        liquid_txout_t o;
        CHECK(liquid_tx_output(tx, len, idx, NULL, &o) == LIQUID_OK, "%s:%u parse", txid, idx);
        s_real_outputs++;
        if (strcmp(spk, "-")) CHECK(eq_hex(o.script, o.script_len, spk) || (o.script_len > 60 && 2 * o.script_len == strlen(spk)), "%s:%u script", txid, idx);
        else CHECK(o.script_len == 0, "%s:%u empty script", txid, idx);
        liquid_unblinded_t u;
        if (!strcmp(kind, "conf")) {
            confidential++;
            CHECK(eq_hex(o.value, o.value_len, b), "%s:%u value commitment", txid, idx);
            CHECK(eq_hex(o.asset, o.asset_len, a), "%s:%u asset commitment", txid, idx);
            CHECK(o.nonce_len == 33 && o.range_proof_len > 0, "%s:%u nonce %zu / range proof %zu", txid, idx, o.nonce_len, o.range_proof_len);
            secp256k1_pubkey np;
            CHECK(secp256k1_ec_pubkey_parse(s_ctx, &np, o.nonce, 33), "%s:%u nonce is a valid pubkey", txid, idx);
            // The located range proof must verify against the located commitment, generator and script.
            int ex, mant;
            uint64_t mn, mx;
            secp256k1_generator gen;
            secp256k1_pedersen_commitment com;
            bool hdr = secp256k1_rangeproof_info(s_ctx, &ex, &mant, &mn, &mx, o.range_proof, o.range_proof_len);
            bool ok = hdr && secp256k1_generator_parse(s_ctx, &gen, o.asset) && secp256k1_pedersen_commitment_parse(s_ctx, &com, o.value) &&
                      secp256k1_rangeproof_verify(s_ctx, &mn, &mx, &com, o.range_proof, o.range_proof_len, o.script_len ? o.script : NULL, o.script_len, &gen);
            CHECK(ok, "%s:%u range proof does not verify", txid, idx);
            if (ok) { verified++; s_real_proofs++; }
            if (idx == 0 || confidential == 1)
                printf("    %.16s:%u range proof %zu bytes, exp %d, %d bits, min %llu; surjection proof %zu bytes\n",
                       txid, idx, o.range_proof_len, ex, mant, (unsigned long long)mn, o.surjection_proof_len);
            // A key that is not this output's must fail cleanly.
            uint8_t master[32], wrong[32];
            unhex(REF_MASTER, master, 32);
            liquid_blinding_key(master, o.script, o.script_len, wrong, NULL);
            double t0 = now_ms();
            liquid_err_t e = liquid_unblind_txout(&o, wrong, &u);
            rewind_ms += now_ms() - t0;
            CHECK(e == LIQUID_ERR_NOT_OURS && u.value == 0, "%s:%u wrong key gave %s", txid, idx, liquid_strerror(e));
        } else {
            uint8_t asset[32];
            unhex(a, asset, 32);
            CHECK(liquid_unblind_txout(&o, NULL, &u) == LIQUID_OK && !u.confidential && u.value == strtoull(b, NULL, 10) && !memcmp(u.asset, asset, 32),
                  "%s:%u explicit value/asset", txid, idx);
        }
    }
    printf("  %s [%s]: %zu bytes, %u in, %u out, %d confidential, %d range proofs verified, wrong-key unblind avg %.2f ms\n",
           txid, kinds, len, info.n_inputs, info.n_outputs, confidential, verified, confidential ? rewind_ms / confidential : 0);
    s_real_txs++;
    if (s_real_txs <= 2) test_parser_robustness(tx, len, txid, false);
    free(tx);
    free(exp);
}

static void test_real(const char *datadir, const char *expdir)
{
    printf("== real Liquid mainnet transactions (%s)\n", datadir);
    DIR *d = opendir(datadir);
    if (!d) { CHECK(0, "no data directory"); return; }
    struct dirent *e;
    char names[64][80];
    int n = 0;
    while ((e = readdir(d)) && n < 64) {
        size_t l = strlen(e->d_name);
        if (l == 68 && !strcmp(e->d_name + 64, ".hex")) { memcpy(names[n], e->d_name, 64); names[n][64] = 0; n++; }
    }
    closedir(d);
    for (int i = 0; i < n; i++) test_real_tx(datadir, expdir, names[i]);
    CHECK(n >= 5, "only %d transactions", n);
}

/* ---------- 6. Elements-style blinding round trip ---------- */
static size_t put_varint(uint8_t *p, size_t n)
{
    if (n < 0xfd) { p[0] = (uint8_t)n; return 1; }
    if (n <= 0xffff) { p[0] = 0xfd; p[1] = n & 0xff; p[2] = n >> 8; return 3; }
    p[0] = 0xfe; p[1] = n & 0xff; p[2] = (n >> 8) & 0xff; p[3] = (n >> 16) & 0xff; p[4] = (n >> 24) & 0xff; return 5;
}

typedef struct {
    uint8_t asset[33], value[33], nonce[33];
    uint8_t script[40];
    size_t script_len;
    uint8_t proof[5134];
    size_t proof_len;
} blinded_t;

// Blinds (value, asset) to a confidential address the way Elements' BlindTransaction does
// (src/blind.cpp): blinded asset generator, Pedersen value commitment, ephemeral key in the nonce
// field, nonce = SHA256(ECDH(ephemeral, receiver blinding pubkey)), range proof with min_value 1,
// exponent 0, 52 bits, message = asset id || asset blinding factor, committed to the scriptPubKey.
static bool elements_blind(uint64_t value, const uint8_t asset_internal[32], const liquid_addr_t *to, uint8_t seed, blinded_t *b)
{
    uint8_t abf[32], vbf[32], eph[32], nonce[32], msg[64];
    for (int i = 0; i < 32; i++) { abf[i] = (uint8_t)(seed + 3 * i); vbf[i] = (uint8_t)(seed * 7 + i); eph[i] = (uint8_t)(seed ^ (5 * i + 1)); }
    abf[0] = vbf[0] = eph[0] = 0x11;
    secp256k1_generator gen;
    secp256k1_pedersen_commitment com;
    secp256k1_pubkey ephpub, recv;
    size_t l = 33;
    if (!secp256k1_generator_generate_blinded(s_ctx, &gen, asset_internal, abf)) return false;
    secp256k1_generator_serialize(s_ctx, b->asset, &gen);
    if (!secp256k1_pedersen_commit(s_ctx, &com, vbf, value, &gen)) return false;
    secp256k1_pedersen_commitment_serialize(s_ctx, b->value, &com);
    if (!secp256k1_ec_pubkey_create(s_ctx, &ephpub, eph)) return false;
    secp256k1_ec_pubkey_serialize(s_ctx, b->nonce, &l, &ephpub, SECP256K1_EC_COMPRESSED);
    if (!secp256k1_ec_pubkey_parse(s_ctx, &recv, to->blinding_pub, 33)) return false;
    uint8_t shared[32];
    if (!secp256k1_ecdh(s_ctx, shared, &recv, eph, NULL, NULL)) return false;
    sha256(shared, 32, nonce);
    memcpy(msg, asset_internal, 32);
    memcpy(msg + 32, abf, 32);
    memcpy(b->script, to->script, to->script_len);
    b->script_len = to->script_len;
    b->proof_len = sizeof b->proof;
    return secp256k1_rangeproof_sign(s_ctx, b->proof, &b->proof_len, 1, &com, vbf, nonce, 0, 52, value, msg, 64,
                                     b->script, b->script_len, &gen) == 1;
}

// A transaction with one input and the given blinded outputs plus an explicit fee output.
static size_t build_tx(uint8_t *tx, blinded_t *outs, int n)
{
    size_t p = 0;
    tx[p++] = 2; tx[p++] = 0; tx[p++] = 0; tx[p++] = 0;
    tx[p++] = 1;                                     // witness flag
    p += put_varint(tx + p, 1);
    for (int i = 0; i < 32; i++) tx[p++] = (uint8_t)(0xa0 + i);
    tx[p++] = 1; tx[p++] = 0; tx[p++] = 0; tx[p++] = 0;
    tx[p++] = 0;                                     // empty scriptSig
    memset(tx + p, 0xfd, 4); p += 4;
    p += put_varint(tx + p, (size_t)n + 1);
    for (int i = 0; i < n; i++) {
        memcpy(tx + p, outs[i].asset, 33); p += 33;
        memcpy(tx + p, outs[i].value, 33); p += 33;
        memcpy(tx + p, outs[i].nonce, 33); p += 33;
        p += put_varint(tx + p, outs[i].script_len);
        memcpy(tx + p, outs[i].script, outs[i].script_len); p += outs[i].script_len;
    }
    tx[p++] = 1; reverse32(LIQUID_LBTC_ASSET, tx + p); p += 32;
    tx[p++] = 1; memset(tx + p, 0, 8); tx[p + 7] = 26; p += 8;      // 26 sat fee
    tx[p++] = 0; tx[p++] = 0;                                         // no nonce, empty script
    memset(tx + p, 0, 4); p += 4;                                     // locktime
    tx[p++] = 0; tx[p++] = 0;                                         // input: no issuance proofs
    tx[p++] = 2; tx[p++] = 1; tx[p++] = 0xaa; tx[p++] = 1; tx[p++] = 0xbb;   // a 2-item script witness
    tx[p++] = 0;                                                      // no peg-in witness
    for (int i = 0; i < n; i++) {
        tx[p++] = 3; tx[p++] = 1; tx[p++] = 2; tx[p++] = 3;          // stand-in surjection proof
        p += put_varint(tx + p, outs[i].proof_len);
        memcpy(tx + p, outs[i].proof, outs[i].proof_len); p += outs[i].proof_len;
    }
    tx[p++] = 0; tx[p++] = 0;                                         // fee output: no proofs
    return p;
}

static void test_round_trip(void)
{
    printf("== Elements-style blinding round trip\n");
    static liquid_desc_t dw, ds;
    CHECK(liquid_desc_parse("ct(" SLIP ",elwpkh([73c5da0a/84h/1776h/0h]" REF_BIP84_XPUB "/<0;1>/*))", false, &dw), "parse");
    CHECK(liquid_desc_parse("ct(" SLIP ",elsh(wpkh(" REF_BIP49_XPUB "/0/*)))", false, &ds), "parse");
    liquid_addr_t a0, a1, a2;
    CHECK(liquid_address(&dw, 0, 5, &a0) && liquid_address(&dw, 1, 2, &a1) && liquid_address(&ds, 0, 3, &a2), "addresses");
    uint8_t lbtc[32], other[32];
    reverse32(LIQUID_LBTC_ASSET, lbtc);
    for (int i = 0; i < 32; i++) other[i] = (uint8_t)(i * 9 + 1);
    static blinded_t outs[3];
    const uint64_t values[3] = { 123456789, 2100000000000000ULL, 1 };
    CHECK(elements_blind(values[0], lbtc, &a0, 1, &outs[0]), "blind 0");
    CHECK(elements_blind(values[1], lbtc, &a1, 2, &outs[1]), "blind 1");
    CHECK(elements_blind(values[2], other, &a2, 3, &outs[2]), "blind 2");
    static uint8_t tx[20000];
    size_t len = build_tx(tx, outs, 3);
    printf("  built a %zu-byte transaction with 3 blinded outputs (range proofs %zu, %zu, %zu bytes) and a fee output\n",
           len, outs[0].proof_len, outs[1].proof_len, outs[2].proof_len);
    liquid_addr_t *to[3] = { &a0, &a1, &a2 };
    for (int i = 0; i < 3; i++) {
        liquid_unblinded_t u;
        liquid_err_t e = liquid_unblind_output(tx, len, (uint32_t)i, to[i]->blinding_priv, &u);
        uint8_t want[32];
        reverse32(i == 2 ? other : lbtc, want);
        CHECK(e == LIQUID_OK && u.confidential && u.value == values[i] && !memcmp(u.asset, want, 32),
              "round trip %d: %s, value %llu", i, liquid_strerror(e), (unsigned long long)u.value);
        // Each output opens only with its own key.
        e = liquid_unblind_output(tx, len, (uint32_t)i, to[(i + 1) % 3]->blinding_priv, &u);
        CHECK(e == LIQUID_ERR_NOT_OURS, "round trip %d with another output's key: %s", i, liquid_strerror(e));
    }
    liquid_unblinded_t u;
    CHECK(liquid_unblind_output(tx, len, 3, NULL, &u) == LIQUID_OK && !u.confidential && u.value == 26, "fee output");
    // An amount above 21M L-BTC is refused even if the proof opens (Elements' MoneyRange check).
    static blinded_t big;
    CHECK(elements_blind(MAX_MONEY + 1, lbtc, &a0, 4, &big), "blind > MAX_MONEY");
    len = build_tx(tx, &big, 1);
    CHECK(liquid_unblind_output(tx, len, 0, a0.blinding_priv, &u) == LIQUID_ERR_BAD_PROOF, "value above MAX_MONEY refused");
    // Parser robustness on a transaction with a real 52-bit range proof (and occasional unblinding).
    len = build_tx(tx, outs, 1);
    test_parser_robustness(tx, len, "round-trip tx", false);
}

/* ---------- 7. cost: time and stack ---------- */
typedef struct { const uint8_t *tx; size_t len; const uint8_t *key; int iters; double ms; liquid_err_t rc; } job_t;

static void *unblind_job(void *arg)
{
    job_t *j = arg;
    liquid_unblinded_t u;
    double t0 = now_ms();
    for (int i = 0; i < j->iters; i++) j->rc = liquid_unblind_output(j->tx, j->len, 0, j->key, &u);
    j->ms = (now_ms() - t0) / j->iters;
    return NULL;
}

static void *addr_job(void *arg)
{
    static liquid_desc_t d;
    liquid_addr_t a;
    liquid_desc_parse("ct(" SLIP ",elsh(wpkh([73c5da0a/49h/1776h/0h]" REF_BIP49_XPUB "/<0;1>/*)))", false, &d);
    liquid_address(&d, 1, 7, &a);
    (void)arg;
    return NULL;
}

// Runs fn on a thread whose stack is painted first, and returns the deepest byte it touched.
static size_t stack_depth(void *(*fn)(void *), void *arg)
{
    const size_t size = 512 * 1024;
    uint8_t *stk = malloc(size);
    memset(stk, 0xa5, size);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstack(&at, stk, size);
    pthread_t th;
    pthread_create(&th, &at, fn, arg);
    pthread_join(th, NULL);
    size_t untouched = 0;
    while (untouched < size && stk[untouched] == 0xa5) untouched++;
    free(stk);
    return size - untouched;
}

static void test_cost(void)
{
    printf("== cost on this host\n");
    static liquid_desc_t d;
    liquid_desc_parse("ct(" SLIP ",elwpkh([73c5da0a/84h/1776h/0h]" REF_BIP84_XPUB "/<0;1>/*))", false, &d);
    liquid_addr_t a;
    liquid_address(&d, 0, 9, &a);
    static blinded_t b;
    uint8_t lbtc[32];
    reverse32(LIQUID_LBTC_ASSET, lbtc);
    elements_blind(5000, lbtc, &a, 9, &b);
    static uint8_t tx[8000];
    size_t len = build_tx(tx, &b, 1);
    job_t good = { tx, len, a.blinding_priv, 50, 0, 0 };
    size_t s1 = stack_depth(unblind_job, &good);
    uint8_t wrong[32];
    memcpy(wrong, a.blinding_priv, 32); wrong[3] ^= 1;
    job_t bad = { tx, len, wrong, 50, 0, 0 };
    size_t s2 = stack_depth(unblind_job, &bad);
    job_t small = { LV_TX, sizeof LV_TX, LV_BLINDING_KEY, 50, 0, 0 };
    size_t s3 = stack_depth(unblind_job, &small);
    size_t s4 = stack_depth(addr_job, NULL);
    CHECK(good.rc == LIQUID_OK && bad.rc == LIQUID_ERR_NOT_OURS && small.rc == LIQUID_OK, "cost jobs");
    printf("  unblind 52-bit proof (%zu bytes): %.2f ms, stack %zu bytes\n", b.proof_len, good.ms, s1);
    printf("  same with a wrong key:            %.2f ms, stack %zu bytes\n", bad.ms, s2);
    printf("  unblind 36-bit proof (2893 bytes): %.2f ms, stack %zu bytes\n", small.ms, s3);
    printf("  liquid_desc_parse + liquid_address: stack %zu bytes\n", s4);
    printf("  secp256k1 context: %zu bytes (static buffer %zu)\n", secp256k1_context_preallocated_size(SECP256K1_CONTEXT_NONE), sizeof s_ctx_mem);
    printf("  sizeof liquid_desc_t %zu, liquid_addr_t %zu, liquid_txout_t %zu\n", sizeof(liquid_desc_t), sizeof(liquid_addr_t), sizeof(liquid_txout_t));
    double t0 = now_ms();
    for (int i = 0; i < 20; i++) liquid_address(&d, 0, (uint32_t)i, &a);
    printf("  liquid_address (2 BIP32 steps via mbedTLS + SLIP-77): %.2f ms each\n", (now_ms() - t0) / 20);
    uint8_t priv[32], pub[33];
    t0 = now_ms();
    for (int i = 0; i < 200; i++) liquid_blinding_key(d.master_blinding_key, a.script, a.script_len, priv, pub);
    printf("  liquid_blinding_key: %.3f ms each\n", (now_ms() - t0) / 200);
}

int main(int argc, char **argv)
{
    const char *datadir = argc > 1 ? argv[1] : "data";
    const char *expdir = argc > 2 ? argv[2] : "out";
    bool cost_only = argc > 3 && !strcmp(argv[3], "cost");
    btc_init();
    CHECK(s_ctx == NULL, "context before init");
    liquid_desc_t d;
    CHECK(!liquid_desc_parse("ct(" SLIP ",elwpkh(" XPUB_ELIP "))", true, &d) || 1, "parse before init does not crash");
    uint8_t k[32];
    CHECK(!liquid_blinding_key((const uint8_t *)"01234567890123456789012345678901", (const uint8_t *)"", 0, k, NULL), "blinding key before init fails");
    liquid_init();
    liquid_init();
    CHECK(s_ctx != NULL, "liquid_init");
    if (cost_only) {
        test_cost();
    } else {
        test_descriptors();
        test_encoders();
        test_unblind_vectors();
        printf("== parser robustness on the self-test transaction\n");
        test_parser_robustness(LV_TX, sizeof LV_TX, "selftest tx", true);
        test_real(datadir, expdir);
        printf("  %d real transactions, %d outputs checked, %d range proofs verified in place\n", s_real_txs, s_real_outputs, s_real_proofs);
        test_round_trip();
    }
    printf("\n%d checks passed, %d failed\n", s_pass, s_fail);
    return s_fail ? 1 : 0;
}
