// Wi-Fi (home network, with a fallback setup network), mDNS name and clock.
#include "net.h"
#include "config.h"
#include "sync.h"
#include "app.h"
#include "power.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "mdns.h"

static esp_netif_t *s_sta, *s_ap_if;
static bool s_ap, s_connected, s_scanning, s_sntp, s_fast;
static int s_fail;
static bool s_joined_once;                // joined since the start, or since the Wi-Fi settings last changed
static int64_t s_try_from_ms;             // when this try began (ms since boot)
static char s_ssid[33], s_pass[65], s_ip[16], s_mac[18], s_mac_tail[5], s_ap_ssid[33], s_host[36], s_ntp[64];
static esp_timer_handle_t s_retry;

static void start_ap(void)
{
    if (s_ap) return;
    wifi_config_t ap = {0};
    strlcpy_safe((char *)ap.ap.ssid, s_ap_ssid, sizeof ap.ap.ssid);
    ap.ap.ssid_len = strlen(s_ap_ssid);
    ap.ap.channel = 1;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    s_ap = true;
    pb_log("wifi: setup network %s is up", s_ap_ssid);
    ui_request();
}

static void stop_ap(void)
{
    if (!s_ap) return;
    esp_wifi_set_mode(WIFI_MODE_STA);
    s_ap = false;
}

static void set_sta_config(void)
{
    wifi_config_t sta = {0};
    strlcpy_safe((char *)sta.sta.ssid, s_ssid, sizeof sta.sta.ssid);
    strlcpy_safe((char *)sta.sta.password, s_pass, sizeof sta.sta.password);
    sta.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    sta.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    // a refresh on battery: straight to the access point of the last refresh, no scan (falls back if that fails)
    int ch = 0;
    if (s_fast && power_ap_hint(s_ssid, sta.sta.bssid, &ch)) {
        sta.sta.bssid_set = true;
        sta.sta.channel = (uint8_t)ch;
        sta.sta.scan_method = WIFI_FAST_SCAN;
    }
    esp_wifi_set_config(WIFI_IF_STA, &sta);
}

static void sntp_done(struct timeval *tv) { (void)tv; power_note_sntp(); }

static void retry_cb(void *arg)
{
    if (!s_connected && !s_scanning && s_ssid[0]) esp_wifi_connect();
}

static void apply_time(void)
{
    config_t *c = malloc(sizeof *c);
    if (!c) return;
    config_snapshot(c);
    setenv("TZ", c->tz_posix[0] ? c->tz_posix : "UTC0", 1);
    tzset();
    // a refresh on battery asks the time server about once a day: the clock runs through deep sleep
    if (c->ntp[0] && (strcmp(c->ntp, s_ntp) != 0 || !s_sntp) && !power_sntp_skip()) {
        if (s_sntp) esp_netif_sntp_deinit();
        strlcpy_safe(s_ntp, c->ntp, sizeof s_ntp);
        esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG(s_ntp);
        sc.sync_cb = sntp_done;
        s_sntp = esp_netif_sntp_init(&sc) == ESP_OK;
    }
    free(c);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_ssid[0]) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        bool was = s_connected;
        s_connected = false;
        s_ip[0] = 0;
        if (was) pb_log("wifi: lost connection to %s", s_ssid);
        if (s_fast) { s_fast = false; set_sta_config(); }   // the quick way did not work: scan as usual
        if (!s_scanning && s_ssid[0]) {
            s_fail++;
            if (s_fail == 4) { pb_log("wifi: cannot join %s", s_ssid); start_ap(); }
            esp_timer_stop(s_retry);
            esp_timer_start_once(s_retry, (s_ap ? 10 : 2) * 1000000ULL);
        }
        if (was) { sync_request(); ui_request(); }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        snprintf(s_ip, sizeof s_ip, IPSTR, IP2STR(&e->ip_info.ip));
        s_connected = true;
        s_joined_once = true;
        s_fail = 0;
        pb_log("wifi: joined %s, address %s", s_ssid, s_ip);
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) power_note_ap(s_ssid, ap.bssid, ap.primary, ap.rssi);
        stop_ap();
        sync_request();
        ui_request();
    }
}

void net_init(void)
{
    config_t *c = malloc(sizeof *c);
    config_snapshot(c);
    strlcpy_safe(s_ssid, c->wifi_ssid, sizeof s_ssid);
    strlcpy_safe(s_pass, c->wifi_pass, sizeof s_pass);
    strlcpy_safe(s_host, c->hostname, sizeof s_host);

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_mac, sizeof s_mac, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_mac_tail, sizeof s_mac_tail, "%02X%02X", mac[4], mac[5]);
    char clean[20];
    int o = 0;
    for (const char *p = c->name; *p && o < 16; p++)
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) clean[o++] = *p;
    clean[o] = 0;
    snprintf(s_ap_ssid, sizeof s_ap_ssid, "%s-%s", o ? clean : "Piggybank", s_mac_tail);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap_if = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, s_host);
    wifi_init_config_t wic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wic));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL, NULL);
    esp_timer_create_args_t ta = { .callback = retry_cb, .name = "wifi_retry" };
    esp_timer_create(&ta, &s_retry);

    esp_wifi_set_mode(WIFI_MODE_STA);
    s_fast = power_run() == PW_RUN_REFRESH;
    if (s_ssid[0]) set_sta_config();
    else start_ap();
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(s_host);
        mdns_instance_name_set(c->name);
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
    free(c);
    apply_time();
}

void net_get_info(net_info_t *out)
{
    memset(out, 0, sizeof *out);
    out->setup_ap = s_ap;
    out->connected = s_connected;
    out->joining = net_joining(s_ssid[0] != 0, s_connected, s_joined_once, s_ap, s_fail, esp_timer_get_time() / 1000 - s_try_from_ms);
    strlcpy_safe(out->ssid, s_ssid, sizeof out->ssid);
    strlcpy_safe(out->ip, s_ip, sizeof out->ip);
    strlcpy_safe(out->mac, s_mac, sizeof out->mac);
    strlcpy_safe(out->mac_tail, s_mac_tail, sizeof out->mac_tail);
    strlcpy_safe(out->ap_ssid, s_ap_ssid, sizeof out->ap_ssid);
    strlcpy_safe(out->hostname, s_host, sizeof out->hostname);
    if (s_connected) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out->rssi = ap.rssi;
    }
}

void net_apply_wifi(void)
{
    config_t *c = malloc(sizeof *c);
    if (!c) return;
    config_snapshot(c);
    strlcpy_safe(s_ssid, c->wifi_ssid, sizeof s_ssid);
    strlcpy_safe(s_pass, c->wifi_pass, sizeof s_pass);
    free(c);
    s_fail = 0;
    s_joined_once = false;                       // a new network: "connecting" again until it joins or fails
    s_try_from_ms = esp_timer_get_time() / 1000;
    esp_timer_stop(s_retry);
    if (!s_ssid[0]) {
        start_ap();
        esp_wifi_disconnect();
        return;
    }
    pb_log("wifi: joining %s", s_ssid);
    set_sta_config();
    if (s_connected) esp_wifi_disconnect();   // the disconnect event schedules the reconnect
    else esp_wifi_connect();
}

void net_apply_identity(void)
{
    config_t *c = malloc(sizeof *c);
    if (!c) return;
    config_snapshot(c);
    if (strcmp(c->hostname, s_host) != 0) {
        strlcpy_safe(s_host, c->hostname, sizeof s_host);
        mdns_hostname_set(s_host);
        esp_netif_set_hostname(s_sta, s_host);
    }
    mdns_instance_name_set(c->name);
    free(c);
    apply_time();
}

void net_scan(cJSON *arr)
{
    s_scanning = true;
    esp_timer_stop(s_retry);
    if (!s_connected) { esp_wifi_disconnect(); vTaskDelay(pdMS_TO_TICKS(150)); }
    wifi_scan_config_t sc = {0};
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        uint16_t n = 24;
        wifi_ap_record_t *recs = calloc(n, sizeof *recs);
        if (recs && esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
            for (int i = 0; i < n; i++) {
                if (!recs[i].ssid[0]) continue;
                bool dup = false;
                for (int j = 0; j < i; j++) if (!strcmp((char *)recs[j].ssid, (char *)recs[i].ssid)) { dup = true; break; }
                if (dup) continue;   // records come strongest first, so the first one wins
                cJSON *o = cJSON_CreateObject();
                cJSON_AddStringToObject(o, "ssid", (char *)recs[i].ssid);
                cJSON_AddNumberToObject(o, "rssi", recs[i].rssi);
                cJSON_AddBoolToObject(o, "secure", recs[i].authmode != WIFI_AUTH_OPEN);
                cJSON_AddItemToArray(arr, o);
            }
        }
        free(recs);
    }
    s_scanning = false;
    if (!s_connected && s_ssid[0]) esp_wifi_connect();
}
