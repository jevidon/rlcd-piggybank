#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "btc.h"
#include "config.h"
#include "source.h"

#define MAX_COINS 48                 // coins listed per source

// The device as a whole.
// ST_WAITING: nothing is broken, but a source waits on its node (a Liquid node still syncing, starting or busy).
// After any start (0.5.2), nothing is called a failure before it has failed: ST_CONNECTING while Wi-Fi is still
// on its first try (net_info_t.joining), then ST_REFRESHING until every wallet that can be checked has a result
// from this start. Neither is ever kept through a sleep (sync_settle(), sync_snapshot_of()).
typedef enum { ST_STARTING, ST_SYNCING, ST_OK, ST_OFFLINE, ST_NOWALLET, ST_PARTIAL, ST_WAITING, ST_CONNECTING, ST_REFRESHING } sync_status_t;
#define ST_IS_TRYING(s) ((s) == ST_STARTING || (s) == ST_SYNCING || (s) == ST_CONNECTING || (s) == ST_REFRESHING)

// Why a source's last check did not work, for the words on the screen and the dashboard.
typedef enum {
    WHY_NONE,
    WHY_SERVER,          // the mempool server (Bitcoin sources)
    WHY_LQ_NOT_SET,      // no Liquid node set on the Mempool tab
    WHY_LQ_SYNCING,      // the Liquid node is still catching up with the chain (a wait)
    WHY_LQ_STARTING,     // the Liquid node is starting up (a wait)
    WHY_LQ_BUSY,         // the Liquid node is busy: another scan, or its work queue full (a wait)
    WHY_LQ_UNREACHABLE,  // no answer from the Liquid node
    WHY_LQ_LOGIN,        // it refused the username or password (HTTP 401)
    WHY_LQ_DENIED,       // it does not allow a call for this user (HTTP 403, rpcwhitelist)
    WHY_LQ_CHAIN,        // it is on another chain than the wallet
    WHY_LQ_PRUNED,       // it no longer has some blocks the coins are in
    WHY_LQ_ERROR,        // anything else the Liquid node said
} why_t;
// True for the reasons that are a wait on the node, not a fault.
#define WHY_IS_WAIT(w) ((w) == WHY_LQ_SYNCING || (w) == WHY_LQ_STARTING || (w) == WHY_LQ_BUSY)

// One source.
typedef enum {
    SS_WAITING,          // not checked yet
    SS_SYNCING,          // being checked now
    SS_OK,               // the last check worked
    SS_STALE,            // the last check failed; the numbers are from the last one that worked
    SS_FAILED,           // never checked successfully, and the last try failed
    SS_INVALID,          // the text cannot be used; error says why
    SS_UNSUPPORTED,      // recognised, but cannot be counted yet (a Liquid wallet with no Liquid node set)
    SS_INCOMPLETE,       // checked, but some coins could not be read: the amount is too low; error says why
} src_status_t;

typedef struct {
    uint8_t chain;
    uint16_t idx;
    int32_t height;        // 0 = unconfirmed
    int64_t sats;
    char addr[72];
} coin_t;

// Where one source stands, and its last good numbers.
typedef struct {
    int id;                         // the source in the settings; 0 = slot not in use
    uint32_t key;                   // source_key() of the settings this was made from
    source_kind_t kind;
    src_status_t status;
    char error[160];                // why it is invalid, failing or not supported
    uint8_t why;                    // why_t: what kind of problem error describes (WHY_NONE when none)
    int16_t sync_permille;          // WHY_LQ_SYNCING: the node's verification progress, 0..1000; -1 = not known
    int32_t sync_block;             // WHY_LQ_SYNCING: the node's block height; -1 = not known
    // what the text describes
    script_t script;
    bool testnet, both_chains, change_only;
    char check_addr[3][112];        // receive #0, receive #1, change #0 ("" when not covered); Liquid: confidential
    // the last good result
    bool have_data;
    time_t last_good;
    int64_t confirmed, pending;
    int coins_confirmed, coins_pending;   // unspent outputs: confirmed, and the unconfirmed change to that count
    int checked, used, tip;
    char next_addr[112];            // where to deposit: the next unused receive address, or the address itself
    int next_idx;                   // its index on the receive chain, -1 for a single address
    // Liquid: what the last scan saw (see lsync.h)
    int lq_end[2];                  // scan window per chain
    int lq_unspents, lq_other, lq_unreadable, lq_fetched;
    coin_t coins[MAX_COINS];
    int ncoins;
} src_state_t;

typedef struct {
    sync_status_t status;
    char error[200];
    bool have_data;                 // at least one source has a result
    bool wallet_ok;                 // at least one source can be counted
    bool demo;                      // sample numbers (demo mode): src[i] belongs to settings source i
    src_state_t src[MAX_SOURCES];   // by slot, not in settings order: find one with sync_result()
    int syncing_id;                 // the source being checked now, 0 = none
    int progress;                   // addresses it has checked so far
    int progress_of;                // how many it needed last time, 0 = unknown
    int tip;
    double price;                   // in the configured fiat currency, 0 = unknown
    double price_usd;               // in US dollars, from the same answer, 0 = unknown (for the price display)
    char price_cur[4];              // the currency price is in (settings can change before the next sync)
    char fx_cur[4];                 // currency priced as USD x exchange rate (NZD), "" when not in use
    double fx_rate;                 // 1 USD in fx_cur, 0 = none
    char fx_date[12];               // date of that rate, as the source gives it
    int fee;                        // sat/vB
    time_t last_sync;               // the oldest result in the total
} app_state_t;

// Sums over the sources in the settings.
typedef struct {
    int64_t confirmed, pending;
    int coins_confirmed, coins_pending;
    int checked, used;
    int counted;                    // sources with numbers in the total
    int failing;                    // sources whose last check failed (their last good numbers still count)
    int incomplete;                 // sources whose last check could not read every coin
} sync_totals_t;

// 0.5.0: what the faces need of the results, small enough to keep in RTC memory through deep sleep.
typedef struct {
    uint32_t key, last_good;
    int16_t id, sync_permille;
    uint8_t kind, status, why, have_data;
    int32_t sync_block, coins_confirmed, coins_pending, checked, used, tip, next_idx;
    int64_t confirmed, pending;
    char next_addr[112];
    char error[96];
} sync_src_snap_t;
typedef struct {
    uint8_t status, have_data, wallet_ok, nsrc;
    int32_t tip, fee;
    uint32_t last_sync;
    double price, price_usd, fx_rate;
    char price_cur[4], fx_cur[4], fx_date[12];
    char error[120];
    sync_src_snap_t src[MAX_SOURCES];
} sync_snap_t;

void sync_prepare(void);             // the state, without starting the task (sync_init does both)
void sync_init(void);
// The results now, and back: sync_restore() before the first sync_step() makes the faces show the remembered
// numbers until each wallet has been checked again; a check that fails keeps them, marked old.
void sync_snapshot(sync_snap_t *out);
void sync_snapshot_of(const app_state_t *s, sync_snap_t *out);
void sync_restore(const sync_snap_t *in);
// A copy of the state as it should stay on the panel when a refresh is cut short: wallets still being checked,
// and wallets not checked since boot (numbers remembered from before the sleep), keep their last numbers,
// marked not updated, and the device does not say it is still checking or that all is up to date.
void sync_settle(app_state_t *s);

// What this boot has checked, as of the end of the sync task's last pass (0.5.1).
typedef struct {
    bool known;            // the sources have been read from the settings and prepared
    bool connected;        // a pass found Wi-Fi connected
    bool price_tried;      // the price was asked for
    int usable;            // sources that can be checked
    int ok, failed;        // of those, with a result since boot: it worked / it did not
    int unchecked;         // of those, with no result since boot
    int running;           // of those, being checked now or due to be (with or without a result before)
    uint16_t fresh;        // slots (bit k: app_state_t.src[k]) with a result since boot
    bool done;             // see sync_cycle_done()
} sync_cycle_t;
void sync_cycle_info(sync_cycle_t *out);
// The refresh is done: the sources are known, and either none can be checked, or Wi-Fi is up, every one that
// can be checked has a result since boot (it worked or not), none is still being checked, and the price was
// asked for. False before the first pass has finished preparing the sources.
bool sync_cycle_done(void);
int sync_derive_count(void);         // Bitcoin addresses derived since boot (for the tests of the address cache)
void sync_request(void);             // check every source now
void sync_settings_changed(void);    // settings changed: check the sources that need it, not the others
void sync_get(app_state_t *out);     // thread-safe copy
const char *sync_status_name(sync_status_t s);
const char *sync_source_status_name(src_status_t s);
const char *sync_why_name(uint8_t why);   // "liquid-syncing", ...; "" for WHY_NONE

// How many sources to show: the settings' count (one sample source in demo mode without any).
int sync_source_count(const config_t *c, const app_state_t *s);
// The result for settings source i, or NULL when there is none for its current text yet.
const src_state_t *sync_result(const config_t *c, const app_state_t *s, int i);
// Totals over the sources in the settings now. A removed or re-pasted source drops out straight away.
void sync_totals(const config_t *c, const app_state_t *s, sync_totals_t *t);
// The settings index of the first source that has a deposit address, or -1.
int sync_deposit_source(const config_t *c, const app_state_t *s);

// Demo mode shows fixed sample numbers and pauses real syncing. For layout work without a wallet.
void sync_demo(bool on);
bool sync_demo_active(void);

// One pass of the sync loop: checks whatever is due, then returns milliseconds until the next pass is due.
// full checks every source. The sync task calls this; host tests call it directly.
uint32_t sync_step(bool full);
