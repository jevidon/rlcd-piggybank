#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct {
    bool setup_ap;         // the device's own setup network is up
    bool connected;        // joined the home network and has an address
    bool joining;          // not joined yet, but still on its first try since the start (or since the Wi-Fi settings changed):
                           // "connecting", not "no Wi-Fi" (0.5.2, net_joining())
    char ssid[33];
    char ip[16];
    int  rssi;
    char mac[18];
    char mac_tail[5];
    char ap_ssid[33];
    char hostname[36];
} net_info_t;

// Still joining for the first time, rather than failed. A join takes about 3 s with the access point
// remembered from the last refresh and 5 to 7 s with a scan; after 20 s (about three times the slowest usual
// join, and roughly when the retries below have failed twice), or once the join has failed four times and the
// setup network is started (the existing "cannot join" point), it counts as failed. Once joined, a lost
// connection is a failure straight away, as before.
#define NET_JOIN_LIMIT_MS 20000
static inline bool net_joining(bool ssid_set, bool connected, bool joined_once, bool setup_ap, int fails, int64_t ms_since_try)
{
    return ssid_set && !connected && !joined_once && !setup_ap && fails < 4 && ms_since_try < NET_JOIN_LIMIT_MS;
}

void net_init(void);
void net_get_info(net_info_t *out);
void net_apply_wifi(void);       // Wi-Fi name or password changed
void net_apply_identity(void);   // hostname, time zone or time server changed
// Fills arr with {ssid, rssi, secure} objects. Blocks for a few seconds.
void net_scan(cJSON *arr);
