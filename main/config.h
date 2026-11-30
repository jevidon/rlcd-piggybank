#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "cJSON.h"
#include "source.h"

typedef struct {
    // wallets: what is added up, in the order shown
    source_cfg_t sources[MAX_SOURCES];
    int  nsources;
    int  next_source_id;         // the id the next added source gets; ids are never reused
    // scanning and goal: apply to all sources, the goal to the total
    int  gap_limit;
    bool scan_change;
    bool include_unconfirmed;
    bool goal_enabled;
    int64_t goal_sats;
    char goal_label[32];
    // mempool
    char url[160];
    char network[10];            // auto | mainnet | testnet4 | signet
    char tls[8];                 // verify | ca | skip
    char ca_pem[4096];
    int  refresh_seconds;
    char fiat[4];                // off | USD | ... | NZD
    char fx_url[100];            // where the USD to NZD rate comes from (Frankfurter API)
    // Liquid node: Elements Core JSON-RPC over HTTP with basic auth
    char liquid_url[160];        // e.g. http://192.0.2.10:7041; empty = none
    char liquid_user[64];
    char liquid_pass[128];       // secret: stored, never shown (the dashboard sees has_rpc_pass)
    // display
    char face[10];               // balance | goal | deposit | stats | price
    char unit[6];                // sats | btc | USD | NZD (a fiat unit always matches fiat)
    bool flip, invert, show_header, show_footer, privacy;
    char key_action[10];         // face | privacy | refresh
    // the bitcoin price beside the balance, and the battery level (0.4.0)
    char price_show[8];          // off | price | sats | both ("sats" = sats per dollar)
    char price_in[8];            // usd | same (the fiat currency of the amounts; US dollar when fiat is off)
    char price_where[8];         // footer | line | strip | header (bottom bar, line under the balance, info strip, top bar)
    char battery[8];             // off | icon | percent (drawn only when power is battery)
    // device
    char name[32];
    char hostname[36];
    char pass_hash[65];          // sha256 hex of the dashboard password, empty = none
    char wifi_ssid[33];
    char wifi_pass[65];
    char timezone[48];
    char tz_posix[64];
    char clock[4];               // 24 | 12
    char ntp[64];
    char power[8];               // usb | battery
    bool sleep;                  // 0.5.0: on battery, sleep between refreshes (only with power = battery)
    int  battery_minutes;        // the refresh interval while sleeping on battery: 15, 30, 60, 120, 240 or 720
} config_t;

// What a settings change touched, so the caller knows what to restart.
typedef struct {
    bool wifi;                   // Wi-Fi name or password
    bool sync;                   // anything the sync uses: sources, scanning, servers, fiat, refresh interval
    bool net;                    // hostname, time zone, time server, device name
    bool conflict;               // refused because the request was made from an out-of-date view (HTTP 409)
    int  added_id;               // id given to a source added by this request, 0 = none
} config_change_t;

void config_init(void);                       // load from flash or defaults
void config_snapshot(config_t *dst);          // thread-safe copy
// Build the JSON the dashboard sees (secrets replaced by has_* flags).
cJSON *config_to_json(void);
// Merge a (partial) JSON document into the settings and save. The Liquid node is the "liquid" section:
// {"url", "rpc_user", "rpc_pass"}; rpc_pass is write-only like the Wi-Fi password ("" removes it). Returns false and fills err on bad input;
// nothing is changed then. Besides the wallet/mempool/display/device sections, a request may carry one
// change to the list of sources, by id:
//   "source_add":    {"label", "text", "script_type"}        the kind is worked out from the text
//   "source_update": {"id", and any of "label", "text", "script_type"}
//   "source_remove": id
//   "source_order":  [ids]   must name exactly the sources the device has, else refused as a conflict
// A whole "sources" list, and the single-wallet fields of older firmware (wallet.label, wallet.descriptor,
// wallet.script_type), are refused as a conflict: they come from an out-of-date page or tool and could
// overwrite newer changes.
// A fiat display unit and the fiat price move together: setting display.unit to USD or NZD sets
// mempool.fiat to match, and setting mempool.fiat to something else puts display.unit back to sats.
bool config_apply_json(const cJSON *root, char *err, size_t errlen, config_change_t *changed);
// Change one display field from the device itself (KEY button) and save.
void config_set_face(const char *face);
void config_set_privacy(bool on);
void config_factory_reset(void);
// Counter that goes up every time settings change.
uint32_t config_generation(void);
// True for the display units that lead with a fiat value (USD, NZD).
bool config_unit_is_fiat(const char *unit);
// True when something on the display needs the price: fiat values, a price display, or the Balance or Price face.
bool config_wants_price(const config_t *c);
// The source with this id, or NULL.
const source_cfg_t *config_source(const config_t *c, int id);
