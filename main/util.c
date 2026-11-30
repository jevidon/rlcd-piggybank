#include "util.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"

#define LOG_LINES 48
#define LOG_LEN   112

static char s_log[LOG_LINES][LOG_LEN];
static int s_head, s_count;
static SemaphoreHandle_t s_mtx;
static void (*s_tap)(const char *msg);

static void lock(void)
{
    if (!s_mtx) s_mtx = xSemaphoreCreateMutex();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
}

void pb_log_set_tap(void (*fn)(const char *msg)) { lock(); s_tap = fn; xSemaphoreGive(s_mtx); }
void pb_log_lock(void) { lock(); }
void pb_log_unlock(void) { xSemaphoreGive(s_mtx); }

void pb_log(const char *fmt, ...)
{
    char msg[LOG_LEN - 10];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    ESP_LOGI("pb", "%s", msg);

    char stamp[10] = "--:--:--";
    if (time_is_valid()) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(stamp, sizeof stamp, "%H:%M:%S", &tm);
    }
    lock();
    if (s_tap) s_tap(msg);
    snprintf(s_log[s_head], LOG_LEN, "%s  %s", stamp, msg);
    s_head = (s_head + 1) % LOG_LINES;
    if (s_count < LOG_LINES) s_count++;
    xSemaphoreGive(s_mtx);
}

int pb_log_count(void) { return s_count; }

bool pb_log_get(int i, char *out, size_t outlen)
{
    bool ok = false;
    lock();
    if (i >= 0 && i < s_count) {
        int idx = (s_head - s_count + i + LOG_LINES * 2) % LOG_LINES;
        strlcpy_safe(out, s_log[idx], outlen);
        ok = true;
    }
    xSemaphoreGive(s_mtx);
    return ok;
}

void strlcpy_safe(char *dst, const char *src, size_t n)
{
    if (!n) return;
    if (!src) src = "";
    size_t l = strlen(src);
    if (l >= n) l = n - 1;
    memcpy(dst, src, l);
    dst[l] = 0;
}

void fmt_commas(int64_t v, char *out, size_t outlen)
{
    char digits[24], tmp[32];
    bool neg = v < 0;
    uint64_t u = neg ? (uint64_t)(-v) : (uint64_t)v;
    snprintf(digits, sizeof digits, "%llu", (unsigned long long)u);
    int len = strlen(digits), o = 0;
    if (neg) tmp[o++] = '-';
    for (int i = 0; i < len; i++) {
        tmp[o++] = digits[i];
        int left = len - 1 - i;
        if (left > 0 && left % 3 == 0) tmp[o++] = ',';
    }
    tmp[o] = 0;
    strlcpy_safe(out, tmp, outlen);
}

void fmt_btc(int64_t sats, char *out, size_t outlen)
{
    bool neg = sats < 0;
    uint64_t u = neg ? (uint64_t)(-sats) : (uint64_t)sats;
    snprintf(out, outlen, "%s%llu.%08llu", neg ? "-" : "", (unsigned long long)(u / 100000000ULL), (unsigned long long)(u % 100000000ULL));
}

void fmt_btc_short(int64_t sats, char *out, size_t outlen)
{
    fmt_btc(sats, out, outlen);
    char *dot = strchr(out, '.');
    if (!dot) return;
    char *end = out + strlen(out) - 1;
    while (end > dot && *end == '0') *end-- = 0;
    if (end == dot) *end = 0;
}

const char *fiat_symbol(const char *cur)
{
    if (!strcmp(cur, "USD")) return "$";
    if (!strcmp(cur, "EUR")) return "\xE2\x82\xAC";
    if (!strcmp(cur, "GBP")) return "\xC2\xA3";
    if (!strcmp(cur, "CAD")) return "CA$";
    if (!strcmp(cur, "AUD")) return "A$";
    if (!strcmp(cur, "NZD")) return "NZ$";
    if (!strcmp(cur, "CHF")) return "CHF ";
    if (!strcmp(cur, "JPY")) return "\xC2\xA5";
    return "";
}

void fmt_fiat(double v, const char *cur, char *out, size_t outlen)
{
    const char *sym = fiat_symbol(cur);
    bool whole = !strcmp(cur, "JPY");
    if (v < 0) v = 0;
    char ints[32];
    if (whole) {
        fmt_commas((int64_t)llround(v), ints, sizeof ints);
        snprintf(out, outlen, "%s%s", sym, ints);
    } else {
        int64_t cents = (int64_t)llround(v * 100.0);
        fmt_commas(cents / 100, ints, sizeof ints);
        snprintf(out, outlen, "%s%s.%02d", sym, ints, (int)(cents % 100));
    }
}

bool time_is_valid(void)
{
    return time(NULL) > 1700000000;   // any date after late 2023 means the clock has been set
}

void fmt_clock(time_t t, bool h12, char *out, size_t outlen)
{
    if (t <= 1700000000) { strlcpy_safe(out, "--:--", outlen); return; }
    struct tm tm;
    localtime_r(&t, &tm);
    if (h12) {
        int h = tm.tm_hour % 12;
        if (h == 0) h = 12;
        snprintf(out, outlen, "%d:%02d %s", h, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
    } else {
        snprintf(out, outlen, "%02d:%02d", tm.tm_hour, tm.tm_min);
    }
}

void str_upper(char *s)
{
    for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s -= 32;
}
