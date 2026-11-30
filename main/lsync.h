#pragma once
// Liquid sources: the balance of a ct(slip77(...),elwpkh(...)) wallet from an Elements Core node, by the
// stateless scantxoutset flow in docs/liquid-elements-rpc.md (section 2.8). Runs in the background, one
// wallet at a time, so a slow node never holds up the Bitcoin sources or the web server.
//
// Two tasks:
//  - "lqscan" (internal-RAM stack): talks to the node, keeps the outpoint cache and scan windows, and is
//    the only one that writes them to flash (NVS).
//  - "lqunblind" (LIQUID_UNBLIND_STACK in PSRAM): opens range proofs. It is handed one transaction at a
//    time and does no flash writes and no network (a task whose stack is in PSRAM must not write flash).
#include <stdbool.h>
#include <stdint.h>
#include "config.h"
#include "sync.h"

#define LSYNC_TX_MAX (500 * 1024)     // largest raw transaction read (Liquid's standard maximum is about 400 KB)
#define LSYNC_MAX_UNSPENTS 400        // coins handled per scan
#define LSYNC_CACHE_RAM 512           // outpoints remembered while running
#define LSYNC_CACHE_NVS 128           // outpoints kept in flash across restarts
#define LSYNC_WINDOW 999              // first scan window per chain: indexes 0..999
#define LSYNC_WIDEN_MARGIN 200        // widen when a coin sits within this many of the window's end
#define LSYNC_WIDEN_STEP 1000         // ... to the highest coin's index plus this
#define LSYNC_SCAN_TIMEOUT_S 600      // scantxoutset walks the whole UTXO set: give it ten minutes

typedef struct {
    int id;                           // the source this belongs to
    uint32_t key;                     // source_key() it was started with
    bool cancelled;                   // stopped early; nothing below is valid
    bool ok;                          // the scan finished: the numbers below are valid
    bool incomplete;                  // ok, but some coins could not be read: the amount is too low
    bool widened;                     // a coin sits near the end of the window, which was widened: scan again
    char error[220];                  // why not ok, or why incomplete
    uint8_t why;                      // why_t: the kind of problem in error
    int sync_permille, sync_block;    // WHY_LQ_SYNCING: progress (0..1000, -1 unknown) and block (-1 unknown)
    int64_t confirmed;                // L-BTC in sats (Liquid shows no unconfirmed coins this way)
    int lbtc_coins, other_assets, unreadable, unspents, fetched;
    int height;                       // node's block height at the scan
    int end[2];                       // scan window per chain (last index scanned)
    int next_idx;                     // receive index for deposits: one past the highest coin seen, -1 = none
    char next_addr[112];              // its confidential address
    coin_t coins[MAX_COINS];          // the L-BTC coins; addr holds "txid:vout"
    int ncoins;
} lsync_result_t;

// Loads the cache and windows from flash and starts both tasks. Call once at boot, after liquid_init().
void lsync_init(void);
// Starts scanning one Liquid source with the node in c. False when a scan is already running.
bool lsync_start(int id, uint32_t key, const char *text, const config_t *c);
bool lsync_busy(void);
// Asks the running scan to stop at the next step; it then reports cancelled.
void lsync_cancel(void);
// The finished result, if there is one (then cleared). Call from the sync task.
bool lsync_take(lsync_result_t *out);
// fn runs in the scan task each time a result is ready (the sync task's wake-up).
void lsync_on_done(void (*fn)(void));
// For a source's state: the scan window remembered for this key (LSYNC_WINDOW each when none yet) and the
// highest index a coin has been seen at per chain (-1 when none).
void lsync_window(uint32_t key, int end[2], int high[2]);
