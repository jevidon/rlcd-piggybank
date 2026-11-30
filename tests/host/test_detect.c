// What pasted text is: source kind detection, and checks of single addresses of every type.
// Addresses marked "generated" come from an independent Python bech32/base58 implementation
// (fixed byte patterns, nobody's wallet); the others are published BIP test vectors.
#include "check.h"
#include "source.h"
#include "btc.h"
#include "liquid.h"
#include <stdlib.h>

#define BIP84 "wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyh"
#define XPUB84 "xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V"
#define BIP86 "tr(xpub6BgBgsespWvERF3LHQu6CnqdvfEvtMcQjYrcRzx53QJjSxarj2afYWcLteoGVky7D3UKDP9QyrLprQ3VCECoY49yfdDEHGCtMMj92pReUsQ/<0;1>/*)"
// ELIP-150 test vector 6 (public), a Liquid wallet descriptor with its published checksum. Its key has no
// path, so it describes one address; the ranged form below (same keys, /<0;1>/*) is a whole wallet.
#define ELIP150 "ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH))#545pl285"
#define LQ_KEY "slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04)"
#define LQ_XPUB "xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH"
#define LIQUID_RANGED "ct(" LQ_KEY ",elwpkh(" LQ_XPUB "/<0;1>/*))#lpjmtgvt"

static source_info_t info;

static void kind(const char *name, const char *text, source_kind_t want_kind, bool want_ok, const char *want_name, const char *err_has)
{
    source_check(text, "wpkh", &info);
    char label[160];
    snprintf(label, sizeof label, "detect: %s", name);
    bool good = info.kind == want_kind && info.ok == want_ok &&
                (!want_name || !strcmp(info.name, want_name)) && (!err_has || strstr(info.error, err_has));
    CHECK(label, good, "kind=%s ok=%d name=\"%s\" error=\"%s\"", source_kind_id(info.kind), info.ok, info.name, info.error);
}

static void addr(const char *name, const char *text, bool want_ok, addr_type_t want_type, bool want_test, const char *err_has)
{
    btc_addr_t a;
    bool ok = addr_parse(text, &a);
    char label[160];
    snprintf(label, sizeof label, "address: %s", name);
    bool good = ok == want_ok && (!ok || (a.type == want_type && a.testnet == want_test)) && (!err_has || strstr(a.error, err_has));
    CHECK(label, good, "ok=%d type=%s testnet=%d error=\"%s\"", ok, addr_type_name(a.type), a.testnet, a.error);
}

int main(void)
{
    btc_init();
    liquid_init();
    CHECK("btc self-test vectors (BIP44/49/84/86) on the host", btc_selftest(), "derivation mismatch");

    /* ---------- kinds ---------- */
    kind("BIP84 descriptor", BIP84, SRC_BTC_DESC, true, "Bitcoin wallet, native SegWit", NULL);
    kind("descriptor with line breaks and spaces", "wpkh([73c5da0a/84h/0h/0h]\n  xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)", SRC_BTC_DESC, true, NULL, NULL);
    kind("BIP86 taproot descriptor", BIP86, SRC_BTC_DESC, true, "Bitcoin wallet, Taproot", NULL);
    kind("bare xpub", XPUB84, SRC_BTC_DESC, true, "Bitcoin wallet, native SegWit", NULL);
    kind("descriptor with a wrong checksum", "wpkh([73c5da0a/84h/0h/0h]xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*)#qf45pmyx",
         SRC_BTC_DESC, false, NULL, "checksum after # does not match");
    kind("multisig descriptor", "wsh(sortedmulti(2,xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrjPC7PW6V/<0;1>/*))",
         SRC_BTC_DESC, false, NULL, "multisig");
    kind("truncated xpub", "wpkh(xpub6CatWdiZiodmUeTDp8LT5or8nmbKNcuyvz7WyksVFkKB4RHwCD3XyuvPEbvqAQY3rAPshWcMLoP2fMFMKHPJ4ZeZXYVUhLv1VMrj/<0;1>/*)",
         SRC_BTC_DESC, false, NULL, "characters long");
    kind("single address (native SegWit)", "bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu", SRC_BTC_ADDR, true, "Single Bitcoin address", NULL);
    kind("single address (legacy)", "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA", SRC_BTC_ADDR, true, "Single Bitcoin address", NULL);
    kind("single address (nested)", "37VucYSaXLCAsxYyAPfbSi9eh4iEcbShgf", SRC_BTC_ADDR, true, NULL, NULL);
    kind("single testnet address", "tb1qw508d6qejxtdg4y5r3zarvary0c5xw7kxpjzsx", SRC_BTC_ADDR, true, NULL, NULL);
    kind("bitcoin: payment link", "bitcoin:bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu?amount=0.01&label=x", SRC_BTC_ADDR, true, NULL, NULL);
    CHECK("payment link stored as the bare address", !strcmp(info.text, "bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu"), "text=%s", info.text);
    kind("addr() descriptor", "addr(1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA)", SRC_BTC_ADDR, true, NULL, NULL);
    CHECK("addr() stored as the bare address", !strcmp(info.text, "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA"), "text=%s", info.text);
    kind("upper-case bech32 address", "BC1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7KV8F3T4", SRC_BTC_ADDR, true, NULL, NULL);
    CHECK("upper-case address stored in lower case", !strcmp(info.text, "bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4"), "text=%s", info.text);
    kind("address with a typo", "bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyv", SRC_BTC_ADDR, false, NULL, "built-in check fails");
    kind("Liquid wallet, ct(slip77(...),elwpkh(xpub/<0;1>/*))", LIQUID_RANGED, SRC_LIQUID, true, "Liquid wallet", NULL);
    CHECK("Liquid: counted by this firmware", info.supported && !info.testnet && !info.note[0], "supported=%d note=%s", info.supported, info.note);
    kind("Liquid nested SegWit, with origin", "ct(" LQ_KEY ",elsh(wpkh([00000000/49h/1776h/0h]" LQ_XPUB "/<0;1>/*)))", SRC_LIQUID, true, "Liquid wallet", NULL);
    kind("ELIP-150 vector 6 (a single key): the core's reason", ELIP150, SRC_LIQUID, false, NULL, "covers one address");
    kind("Liquid descriptor without ct(): the core's reason", "elwpkh(" LQ_XPUB "/<0;1>/*)", SRC_LIQUID, false, NULL, "not a confidential Liquid descriptor");
    kind("Liquid descriptor, wrong checksum", "ct(" LQ_KEY ",elwpkh(" LQ_XPUB "/<0;1>/*))#lpjmtgvx", SRC_LIQUID, false, NULL, "checksum");
    kind("Liquid taproot: the core's reason", "ct(" LQ_KEY ",eltr(" LQ_XPUB "/<0;1>/*))", SRC_LIQUID, false, NULL, "Taproot (eltr)");
    kind("Liquid multisig: the core's reason", "ct(" LQ_KEY ",elwsh(multi(1," LQ_XPUB "/<0;1>/*)))", SRC_LIQUID, false, NULL, "multisig");
    kind("Liquid legacy elpkh: the core's reason", "ct(" LQ_KEY ",elpkh(" LQ_XPUB "/<0;1>/*))", SRC_LIQUID, false, NULL, "Legacy elpkh");
    kind("Liquid elip151 blinding key: the core's reason", "ct(elip151,elwpkh(" LQ_XPUB "/<0;1>/*))", SRC_LIQUID, false, NULL, "elip151");
    kind("Liquid plain blinding key: the core's reason", "ct(02dce16018bbbb8e36de7b394df5b5166e9adb7498be7d881a85a09aeecf76b623,elwpkh(" LQ_XPUB "/<0;1>/*))",
         SRC_LIQUID, false, NULL, "plain key");
    kind("Liquid short slip77 key: the core's reason", "ct(slip77(b2396b),elwpkh(" LQ_XPUB "/<0;1>/*))", SRC_LIQUID, false, NULL, "64 hex characters");
    kind("Liquid descriptor cut off", "ct(slip77(b2396b3ee20509cdb64fe24180a14a72dbd671728eaa49bac69d2bdecb5f5a04),elwpkh(xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMw",
         SRC_LIQUID, false, NULL, "brackets");
    kind("empty", "   \n ", SRC_NONE, false, NULL, "Paste a wallet descriptor");
    kind("junk", "hello piggy", SRC_NONE, false, NULL, "not a wallet descriptor");
    kind("extended private key", "wpkh(xprv9s21ZrQH143K3QTDL4LXw2F7HEK3wJUD2nW2nRk4stbPy6cq3jPPqjiChkVvvNKmPGJxWUtg6LnF5kejMRNNU3TGtRBeJgk33yuGBxrMPHi/<0;1>/*)",
         SRC_NONE, false, NULL, "private key");
    kind("WIF private key", "KwDiBf89QgGbjEhKnhXJuH7LrciVrZi3qYjgd9M7rFU73sVHnoWn", SRC_NONE, false, NULL, "private key");
    kind("Lightning invoice", "lnbc2500u1pvjluezpp5qqqsyqcyq5rqwzqfqqqsyqcyq5rqwzqfqqqsyqcyq5rqwzqfqypqdq5xysxxatsyp3k7enxv4jsxqzpu", SRC_NONE, false, NULL, "Lightning");
    kind("Liquid address", "ex1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5r30d03", SRC_NONE, false, NULL, "Liquid address");
    kind("regtest address", "bcrt1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5phstwt", SRC_BTC_ADDR, false, NULL, "regtest");
    char longtext[900];
    memset(longtext, 'a', sizeof longtext - 1);
    longtext[sizeof longtext - 1] = 0;
    kind("very long junk", longtext, SRC_NONE, false, NULL, "too long");
    source_cfg_t s1 = { .id = 1, .kind = "btc-addr", .text = "a", .script_type = "wpkh" }, s2 = s1;
    strcpy(s2.text, "b");
    CHECK("source_key: text change changes the key", source_key(&s1) != source_key(&s2), "same key");
    s2 = s1;
    strcpy(s2.label, "renamed");
    CHECK("source_key: label change keeps the key", source_key(&s1) == source_key(&s2), "key changed");

    /* ---------- single addresses, every type ---------- */
    addr("BIP84 vector, P2WPKH mainnet", "bc1qcr8te4kr609gcawutmrza0j4xv80jy8z306fyu", true, ADDR_P2WPKH, false, NULL);
    addr("BIP86 vector, P2TR mainnet", "bc1p5cyxnuxmeuwuvkwfem96lqzszd02n6xdcjrs20cac6yqjjwudpxqkedrcr", true, ADDR_P2TR, false, NULL);
    addr("BIP44 vector, P2PKH mainnet", "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA", true, ADDR_P2PKH, false, NULL);
    addr("BIP49 vector, P2SH mainnet", "37VucYSaXLCAsxYyAPfbSi9eh4iEcbShgf", true, ADDR_P2SH, false, NULL);
    addr("BIP173 vector, P2WPKH testnet", "tb1qw508d6qejxtdg4y5r3zarvary0c5xw7kxpjzsx", true, ADDR_P2WPKH, true, NULL);
    addr("generated P2WPKH mainnet", "bc1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5fcj4z3", true, ADDR_P2WPKH, false, NULL);
    addr("generated P2WSH mainnet", "bc1qv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzq33t4c8", true, ADDR_P2WSH, false, NULL);
    addr("generated P2TR mainnet", "bc1pv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzqmxtuqm", true, ADDR_P2TR, false, NULL);
    addr("generated P2WPKH testnet", "tb1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5r7fxez", true, ADDR_P2WPKH, true, NULL);
    addr("generated P2WSH testnet", "tb1qv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzqxea6zg", true, ADDR_P2WSH, true, NULL);
    addr("generated P2TR testnet", "tb1pv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzqvwan65", true, ADDR_P2TR, true, NULL);
    addr("generated P2PKH mainnet", "16L5yRNPTuciSgXGHqYwn9N6NeoKqopAu", true, ADDR_P2PKH, false, NULL);
    addr("generated P2SH mainnet", "31nM1WuowNDzocNxPPW9NQWJEtwWpjfcLj", true, ADDR_P2SH, false, NULL);
    addr("generated P2PKH testnet (m...)", "mfcHP2WMCVLsVZA8yrovmhMgxNFW9r98xw", true, ADDR_P2PKH, true, NULL);
    addr("generated P2SH testnet (2...)", "2MsLZ5FqqYpjM1Q1W4X81zMVZTF9gdbhVwd", true, ADDR_P2SH, true, NULL);
    addr("bech32 checksum broken", "bc1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5fcj4z4", false, 0, false, "built-in check fails");
    addr("base58 checksum broken", "1LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabB", false, 0, false, "built-in check fails");
    addr("mixed case", "bc1qCR8te4kr609gcawutmrza0j4xv80jy8z306fyu", false, 0, false, "capital and small");
    addr("v0 program with the bech32m checksum", "bc1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5uyze8n", false, 0, false, "check fails");
    addr("taproot with the old bech32 checksum", "bc1pv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzqw6ms9e", false, 0, false, "check fails");
    addr("segwit v1 with a 20-byte program", "bc1pqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5h64j2c", false, 0, false, "newer kind of SegWit");
    addr("segwit v2", "bc1zv4nxw6rfdf4kcmtwdac8zunnw36hvamc09a8klra0elcpqvzswzqnmjnws", false, 0, false, "newer kind of SegWit");
    addr("regtest", "bcrt1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5phstwt", false, 0, false, "regtest");
    addr("base58 with an unknown version", "LKKHMBjCU89fyFNgSRprDoD8Jb25N8uWvd", false, 0, false, "not a Bitcoin address");
    addr("too short", "bc1qqypq", false, 0, false, NULL);
    addr("leading 1 added to a legacy address", "11LqBGSKuX5yYUonjxT5qGfpUsXKYYWeabA", false, 0, false, NULL);

    /* ---------- the extended key Elements Core is given ---------- */
    char std[120];
    CHECK("zpub turned into the same key as xpub", xpub_standard("zpub6rFR7y4Q2AijBEqTUquhVz398htDFrtymD9xYYfG1m4wAcvPhXNfE3EfH1r1ADqtfSdVCToUG868RvUUkgDKf31mGDtKsAYz2oz2AGutZYs", std, sizeof std) &&
          !strcmp(std, XPUB84), "%s", std);
    CHECK("a damaged key is refused", !xpub_standard("zpub6rFR7y4Q2AijBEqTUquhVz398htDFrtymD9xYYfG1m4wAcvPhXNfE3EfH1r1ADqtfSdVCToUG868RvUUkgDKf31mGDtKsAYz2oz2AGutZYt", std, sizeof std), "accepted");
    return SUMMARY("detect");
}
