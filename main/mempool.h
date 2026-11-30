#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

// Client for a mempool.space-compatible REST API (self-hosted instance).
typedef struct mp_client mp_client_t;

typedef struct {
    int64_t funded, spent;          // confirmed sats in / out
    int tx_count, utxo_count;       // confirmed
    int64_t m_funded, m_spent;      // unconfirmed sats in / out
    int m_tx_count, m_utxo_delta;   // unconfirmed
} mp_addr_stats_t;

// url is what the user typed (http://host[:port][/path]); network is mainnet | testnet4 | signet.
// tls is verify | ca | skip. Returns NULL and fills err when the address is not usable.
mp_client_t *mp_open(const char *url, const char *network, const char *tls, const char *ca_pem, char *err, size_t errlen);
void mp_close(mp_client_t *c);
const char *mp_last_error(mp_client_t *c);
// HTTP status of the last request, or -1 when there was no HTTP answer (timeout, no connection).
int mp_last_status(mp_client_t *c);

bool mp_tip_height(mp_client_t *c, int *height);
bool mp_address(mp_client_t *c, const char *addr, mp_addr_stats_t *out);
// Returns a cJSON array of UTXOs (caller deletes) or NULL.
cJSON *mp_utxos(mp_client_t *c, const char *addr);
bool mp_price(mp_client_t *c, const char *currency, double *price);
// The same lookup, also giving the US dollar price from that one answer (*usd = 0 when it has none).
// Returns whether it had a price in currency.
bool mp_prices(mp_client_t *c, const char *currency, double *price, double *usd);
bool mp_fee(mp_client_t *c, int *sat_per_vb);
