#pragma once
// Liquid (Elements) watch-only support: ct(slip77(...)) descriptors, confidential addresses,
// SLIP-77 blinding keys, an Elements transaction parser and output unblinding.
//
// The master blinding key in a ct(slip77(...)) descriptor cannot spend anything, but it reveals the
// amount and asset of every output the wallet has received. Treat it like the descriptor itself:
// never log it.
//
// Stack: liquid_unblind_txout() and liquid_unblind_output() run secp256k1-zkp's range-proof rewind,
// which keeps large arrays on the stack: 40,384 bytes worst case on the ESP32-S3 by the compiler's
// call-graph stack analysis (-fcallgraph-info=su), 37,704 bytes measured on the host. Measured on the
// device (0.3.0): the boot self-test on a 49,152-byte stack left 8,284 bytes unused (40,868 used), and
// one unblind of a 36-bit proof took 2,271 ms. Call them, and liquid_selftest(), only from a task whose
// stack is at least LIQUID_UNBLIND_STACK bytes. The other functions need less than 4 KB
// (liquid_address() also runs btc.c's mbedTLS derivation).
// Heap: liquid.c allocates nothing itself; mbedtls_md_hmac() inside liquid_blinding_key() takes a few
// hundred bytes briefly. The secp256k1 context lives in a static buffer.
// Thread safety: after liquid_init() (call it once at boot, before other tasks use this module) all
// functions may run in several tasks at once, except liquid_selftest(), which uses static scratch space.
// liquid_address() on one shared liquid_desc_t is safe too: its chain-key cache is filled under btc.c's
// mutex. Do not liquid_desc_parse() into a liquid_desc_t that another task is reading.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "btc.h"

// Minimum task stack (bytes) for the unblinding calls and liquid_selftest(), with headroom: about 24 KB
// above the 40,868 bytes measured on the device. The tasks that use it keep their stack in PSRAM.
#define LIQUID_UNBLIND_STACK (64 * 1024)

typedef enum { LIQUID_ELWPKH, LIQUID_ELSH_WPKH } liquid_script_t;

typedef struct {
    bool ok;
    char error[200];                 // plain-English reason when ok is false
    liquid_script_t script;
    bool testnet;                    // key is a tpub: Liquid testnet prefixes (tex1, tlq1, base58 19/23)
    bool both_chains;                // key ends in /<0;1>/*
    bool change_only;                // key ends in /1/*
    bool single_key;                 // key has no path at all (one address); only with allow_single_key
    char checksum[9];                // checksum of the whole ct(...) text, given or computed
    uint8_t master_blinding_key[32]; // SLIP-77 master blinding key. Secret: do not log or show.
    wallet_desc_t key;               // the inner key, parsed by btc.c's desc_parse()
} liquid_desc_t;

typedef struct {
    uint8_t script[23];              // scriptPubKey: 22 bytes for elwpkh, 23 for elsh(wpkh)
    size_t script_len;
    char address[48];                // unconfidential address (ex1..., or G... for elsh)
    char confidential[112];          // confidential address (lq1..., or VJL... for elsh)
    uint8_t blinding_priv[32];       // SLIP-77 blinding private key for this script. Secret.
    uint8_t blinding_pub[33];        // its public key, the one inside the confidential address
} liquid_addr_t;

// One output of a parsed Elements transaction. All pointers point into the caller's buffer.
// Each commitment includes its prefix byte:
//   asset: 33 bytes, prefix 0x01 explicit asset id (internal byte order), 0x0a/0x0b commitment
//   value: 9 bytes, prefix 0x01 explicit amount (8 bytes big-endian); 33 bytes, prefix 0x08/0x09 commitment
//   nonce: 33 bytes, prefix 0x02/0x03 sender's ephemeral pubkey (or 0x01 explicit)
// A null field (prefix 0x00) has length 1. Proof lengths are 0 when the transaction has no witness.
typedef struct {
    const uint8_t *asset;  size_t asset_len;
    const uint8_t *value;  size_t value_len;
    const uint8_t *nonce;  size_t nonce_len;
    const uint8_t *script; size_t script_len;
    const uint8_t *surjection_proof; size_t surjection_proof_len;
    const uint8_t *range_proof;      size_t range_proof_len;
} liquid_txout_t;

typedef struct {
    uint32_t version;
    uint32_t locktime;
    uint32_t n_inputs;
    uint32_t n_outputs;
    bool has_witness;
    size_t size;                     // total serialized size, as explorers show "size"
    size_t base_size;                // size without witness data; weight = 3 * base_size + size
    uint8_t txid[32];                // display byte order (as shown by explorers and RPC)
} liquid_tx_info_t;

typedef enum {
    LIQUID_OK = 0,
    LIQUID_ERR_ARG,          // bad argument, or liquid_init() not called
    LIQUID_ERR_TX,           // transaction bytes malformed, truncated or with trailing data
    LIQUID_ERR_NO_OUTPUT,    // the transaction has no output with that index
    LIQUID_ERR_NOT_OURS,     // the range proof does not open with this blinding key
    LIQUID_ERR_BAD_PROOF,    // commitment, nonce or range proof malformed, or opened data inconsistent
    LIQUID_ERR_UNSUPPORTED,  // e.g. explicit value with a blinded asset, or no nonce
} liquid_err_t;

typedef struct {
    uint64_t value;          // amount in satoshis (L-BTC sats for the L-BTC asset)
    uint8_t asset[32];       // asset id in display byte order; compare with LIQUID_LBTC_ASSET
    bool confidential;       // false when the output was explicit (not blinded)
} liquid_unblinded_t;

// L-BTC asset id on Liquid mainnet, display byte order: 6f0279e9...381c526d.
extern const uint8_t LIQUID_LBTC_ASSET[32];
// L-BTC asset id on Liquid testnet: 144c6543...85819a49.
extern const uint8_t LIQUID_TESTNET_LBTC_ASSET[32];

// Sets up the secp256k1 context. Safe to call more than once; the other functions fail with
// LIQUID_ERR_ARG (or false) until it has been called. Call after btc_init().
void liquid_init(void);

// True when raw (ignoring leading whitespace) starts with "ct(": use liquid_desc_parse() for it.
bool liquid_is_ct_descriptor(const char *raw);

// Parses ct(slip77(<64 hex>),elwpkh(KEY)) or ct(slip77(<64 hex>),elsh(wpkh(KEY))), with or without
// "#checksum" (checked when present, computed when absent). wpkh(...) and sh(wpkh(...)) without the
// "el" prefix are accepted inside ct() too. KEY is any key btc.c accepts: [origin]xpub/<0;1>/*,
// /0/* or /1/*. A KEY with no path describes one address; it is refused unless allow_single_key
// (used by the test vectors). Whitespace is ignored. On failure out->ok is false and out->error says why.
bool liquid_desc_parse(const char *raw, bool allow_single_key, liquid_desc_t *out);

// Script, both addresses and the blinding key pair for address idx on chain 0 (receive) or 1 (change).
// For a single-key descriptor only chain 0, idx 0 exists. Costs one BIP32 public derivation via btc.c
// (mbedTLS, about 0.2 s on the device; two the first time on each chain, then the chain key is cached
// in d->key) plus one fast secp256k1 multiplication for the blinding pubkey.
bool liquid_address(liquid_desc_t *d, int chain, uint32_t idx, liquid_addr_t *out);

// SLIP-77: blinding private key = HMAC-SHA256(master, scriptPubKey), and its compressed public key.
// Needs no BIP32 derivation, so it suits a node that returns the scriptPubKey of each coin.
// pub may be NULL. False only if the result is not a valid key (probability about 2^-128).
bool liquid_blinding_key(const uint8_t master[32], const uint8_t *script, size_t script_len,
                         uint8_t priv[32], uint8_t pub[33]);

// Walks a whole serialized Elements transaction, checks that it is well formed and ends exactly at
// len, and fills info (may be NULL). If out is not NULL, also returns output number vout
// (LIQUID_ERR_NO_OUTPUT if there is none). Never reads outside tx[0..len).
liquid_err_t liquid_tx_output(const uint8_t *tx, size_t len, uint32_t vout,
                              liquid_tx_info_t *info, liquid_txout_t *out);

// Unblinds one parsed output with its blinding private key, with the same checks as Elements'
// UnblindConfidentialPair: range-proof rewind against the value commitment, generator and script,
// then the recovered asset id and asset blinding factor must reproduce the asset commitment.
// Explicit outputs are returned as they are (confidential = false) without using the key.
// Needs LIQUID_UNBLIND_STACK of stack.
liquid_err_t liquid_unblind_txout(const liquid_txout_t *o, const uint8_t blinding_priv[32],
                                  liquid_unblinded_t *res);

// liquid_tx_output() followed by liquid_unblind_txout(). Needs LIQUID_UNBLIND_STACK of stack.
// Callers that know the txid and scriptPubKey they expect should call liquid_tx_output() themselves
// and compare info.txid and out.script before unblinding.
liquid_err_t liquid_unblind_output(const uint8_t *tx, size_t len, uint32_t vout,
                                   const uint8_t blinding_priv[32], liquid_unblinded_t *res);

// Decodes hex (upper or lower case) into out. Returns the number of bytes, or 0 if hex_len is odd,
// a character is not hex, or the result would not fit in out_cap. out may equal hex (in place).
size_t liquid_hex_decode(const char *hex, size_t hex_len, uint8_t *out, size_t out_cap);

// 32 bytes -> 64 lowercase hex characters plus NUL (asset ids and txids in display order).
void liquid_hex32(const uint8_t b[32], char out[65]);

// Short English text for an error code.
const char *liquid_strerror(liquid_err_t e);

// Checks published vectors (ELIP-150 descriptors 6 and 7, both addresses each; a checksum; the
// libwally-core unblinding vector wrapped in a transaction, with the right and a wrong key) and logs
// the result through pb_log. Returns true when all pass. Needs LIQUID_UNBLIND_STACK of stack.
bool liquid_selftest(void);
