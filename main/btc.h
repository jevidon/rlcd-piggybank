#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum { SCRIPT_PKH, SCRIPT_SH_WPKH, SCRIPT_WPKH, SCRIPT_TR } script_t;

typedef struct {
    bool ok;
    char error[200];
    script_t script;
    bool testnet;
    bool both_chains;      // descriptor covers receive and change
    bool change_only;      // descriptor is /1/* only
    bool bare;             // a bare extended key was pasted, not a descriptor
    bool needs_script;     // bare xpub/tpub: address type has to come from the settings
    char checksum[9];      // descriptor checksum (given or computed), empty for bare keys
    uint8_t chaincode[32];
    uint8_t pubkey[33];
    // derived lazily: the /0 and /1 branch keys
    bool chain_ready[2];
    uint8_t chain_cc[2][32];
    uint8_t chain_pub[2][33];
} wallet_desc_t;

typedef enum { ADDR_P2PKH, ADDR_P2SH, ADDR_P2WPKH, ADDR_P2WSH, ADDR_P2TR } addr_type_t;

// One Bitcoin address, checked.
typedef struct {
    bool ok;
    char error[160];
    addr_type_t type;
    bool testnet;          // tb1..., m/n..., 2... (testnet4 and signet)
    char addr[96];         // as the server wants it: bech32 in lower case
} btc_addr_t;

void btc_init(void);
// Parses a watch-only descriptor or a bare xpub/ypub/zpub. script_hint is used for bare xpubs.
bool desc_parse(const char *raw, const char *script_hint, wallet_desc_t *out);
// Checks a single address: format, built-in checksum, network. Accepts a bitcoin: link too.
bool addr_parse(const char *raw, btc_addr_t *out);
// "Native SegWit", "Taproot", ...
const char *addr_type_name(addr_type_t t);
// Descriptor checksum (the 8 characters after #) of a descriptor body. False on a character a descriptor cannot hold.
bool desc_checksum(const char *body, char out[9]);
// Address number idx on chain 0 (receive) or 1 (change).
bool wallet_address(wallet_desc_t *w, int chain, uint32_t idx, char *out, size_t outlen);
// Compressed public key number idx on chain 0 (receive) or 1 (change), the key behind wallet_address().
bool wallet_pubkey(wallet_desc_t *w, int chain, uint32_t idx, uint8_t pub[33]);
// The same extended public key with the standard version bytes (ypub/zpub -> xpub, upub/vpub -> tpub), for
// software that knows only those (Elements Core). key is the 111 characters of the key. False if it is damaged.
bool xpub_standard(const char *key, char *out, size_t outlen);
const char *script_name(script_t s);
// Derives known test-vector addresses and logs the result. Returns true when all match.
bool btc_selftest(void);
