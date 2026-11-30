// The parts of the sleep feature that run the same on the device and on the computer (the emulator and the
// tests): the setting check, the names, and the report the dashboard reads.
#include "power.h"
#include <string.h>

bool power_sleep_mode(const config_t *c)
{
    return c->sleep && !strcmp(c->power, "battery");
}

const char *power_run_name(pw_run_t r)
{
    switch (r) {
    case PW_RUN_REFRESH: return "refresh";
    case PW_RUN_FACE: return "face";
    case PW_RUN_LOW: return "low";
    case PW_RUN_EMPTY: return "empty";
    default: return "awake";
    }
}

const char *power_wake_name(pw_wake_t w)
{
    switch (w) {
    case PW_WAKE_TIMER: return "timer";
    case PW_WAKE_SHORT: return "button";
    case PW_WAKE_LONG: return "button-long";
    case PW_WAKE_TEST: return "test";
    default: return "reset";
    }
}

void power_report_json(const power_report_t *r, cJSON *out)
{
    cJSON *p = cJSON_AddObjectToObject(out, "power");
    cJSON_AddBoolToObject(p, "sleep_mode", r->sleep_mode);
    cJSON_AddBoolToObject(p, "usb", r->usb);
    cJSON_AddStringToObject(p, "run", r->run ? r->run : "awake");
    cJSON_AddStringToObject(p, "wake", r->wake ? r->wake : "reset");
    cJSON_AddNumberToObject(p, "awake_until", (double)r->awake_until);
    cJSON_AddNumberToObject(p, "sleeps_at", (double)r->sleeps_at);
    cJSON_AddNumberToObject(p, "limit_minutes", PW_POLL_LIMIT_S / 60);
    cJSON_AddBoolToObject(p, "refresh_only", r->refresh_only);
    cJSON_AddNumberToObject(p, "next_refresh", (double)r->next_refresh);
    cJSON_AddNumberToObject(p, "interval_minutes", r->interval_minutes);
    cJSON *b = cJSON_AddObjectToObject(p, "battery");
    cJSON_AddNumberToObject(b, "mv", r->mv);
    cJSON_AddNumberToObject(b, "pct", r->pct);
    cJSON_AddStringToObject(b, "level", r->level == PW_BAT_EMPTY ? "empty" : r->level == PW_BAT_LOW ? "low" : "ok");
    cJSON *h = cJSON_AddArrayToObject(b, "history");
    for (int i = 0; i < r->nhist; i++) {
        cJSON *e = cJSON_CreateArray();
        cJSON_AddItemToArray(e, cJSON_CreateNumber(r->hist[i].t));
        cJSON_AddItemToArray(e, cJSON_CreateNumber(r->hist[i].mv));
        cJSON_AddItemToArray(e, cJSON_CreateNumber(r->hist[i].pct));
        cJSON_AddItemToArray(e, cJSON_CreateBool(r->hist[i].flags & PW_SAMPLE_USB));
        cJSON_AddItemToArray(h, e);
    }
    double per_day = 0, days = pw_days_left(r->hist, r->nhist, &per_day);
    if (days >= 0) cJSON_AddNumberToObject(b, "days_left", (double)((int)(days * 10 + 0.5)) / 10);
    else cJSON_AddNullToObject(b, "days_left");
    cJSON_AddNumberToObject(b, "pct_per_day", (double)((int)(per_day * 10 + (per_day >= 0 ? 0.5 : -0.5))) / 10);
}
