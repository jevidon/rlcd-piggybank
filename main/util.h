#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <time.h>

// Short app-level log, kept in RAM so the dashboard can show it.
void pb_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int pb_log_count(void);
// Also hands every message to fn, under the log's lock (one at a time; fn must not log). NULL to stop.
void pb_log_set_tap(void (*fn)(const char *msg));
void pb_log_lock(void);                 // hold the log still (for reading what a tap keeps)
void pb_log_unlock(void);
// Copies line i (0 = oldest) into out. Returns false when i is out of range.
bool pb_log_get(int i, char *out, size_t outlen);

// 1234567 -> "1,234,567". Handles negatives.
void fmt_commas(int64_t v, char *out, size_t outlen);
// sats -> "0.02847113"
void fmt_btc(int64_t sats, char *out, size_t outlen);
// sats -> "0.05" (trailing zeros trimmed)
void fmt_btc_short(int64_t sats, char *out, size_t outlen);
// value in a fiat currency -> "$2,847.11"
void fmt_fiat(double v, const char *cur, char *out, size_t outlen);
// how fmt_fiat writes a currency: "$", "NZ$", "€", "CHF " ...; "" for an unknown one
const char *fiat_symbol(const char *cur);
// epoch -> "14:32" or "2:32 PM" in the local zone; "--:--" when t is 0 or the clock is not set.
void fmt_clock(time_t t, bool h12, char *out, size_t outlen);
bool time_is_valid(void);
void str_upper(char *s);
void strlcpy_safe(char *dst, const char *src, size_t n);
