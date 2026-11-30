#pragma once
#include <stdbool.h>
#include <stddef.h>

// Exchange rates for a currency the mempool instance has no price for (NZD). The rate comes from a
// Frankfurter server (European Central Bank reference rates, no API key):
//   GET {base_url}/v1/latest?base=USD&symbols=NZD

// Asks the source now, without the cache. Fills err on failure. Used by the connection test.
bool fx_fetch(const char *base_url, const char *currency, double *rate, char *date, size_t datelen, char *err, size_t errlen);

// The rate the device uses: 1 USD in `currency`, and the date the source gives for it.
// Fetched at most once a day and kept in flash, so a restart or an outage of the source does not lose it;
// when a fetch fails the last good rate is used however old it is. With no rate at all it tries again at
// most every 10 minutes. Returns false only when there has never been a good rate.
// Call from one task only (the sync task).
bool fx_usd_rate(const char *base_url, const char *currency, double *rate, char *date, size_t datelen);
// Why the last fetch made by fx_usd_rate failed ("" after a good one).
const char *fx_last_error(void);
