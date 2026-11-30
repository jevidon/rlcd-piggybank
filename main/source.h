#pragma once
// Wallet sources: the things the device adds up. Each one is a piece of pasted text, and the kind is
// worked out from the text itself.
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define MAX_SOURCES 6
#define SOURCE_TEXT_MAX 600      // longest text kept, without whitespace (a ct() descriptor with origins fits)

typedef enum {
    SRC_NONE = -1,
    SRC_BTC_DESC,                // watch-only descriptor, or a bare xpub/ypub/zpub
    SRC_BTC_ADDR,                // one Bitcoin address
    SRC_LIQUID,                  // Liquid wallet: ct(...) or el...() descriptor
    SRC_KINDS
} source_kind_t;

// One source as stored in the settings.
typedef struct {
    int id;                      // stable across edits and reorders, never reused
    char kind[10];               // btc-desc | btc-addr | liquid
    char label[32];
    char text[SOURCE_TEXT_MAX + 1];
    char script_type[10];        // used only for a bare xpub: wpkh | tr | sh-wpkh | pkh
} source_cfg_t;

// What a piece of text turned out to be.
typedef struct {
    source_kind_t kind;          // SRC_NONE when it is nothing this device knows
    bool ok;                     // well formed and usable (Liquid: well formed)
    bool supported;              // this firmware can count it
    bool testnet;
    char name[48];               // "Bitcoin wallet, native SegWit", "Single Bitcoin address", "Liquid wallet"
    char error[200];             // why it cannot be used ("" when ok)
    char note[160];              // something worth saying even when ok
    char text[SOURCE_TEXT_MAX + 1];   // the text as it would be stored (no whitespace; an address in canonical form)
} source_info_t;

const char *source_kind_id(source_kind_t k);          // "btc-desc", ...; "" for SRC_NONE
source_kind_t source_kind_from_id(const char *id);    // SRC_NONE when unknown
// Default label for a new source of this kind.
const char *source_default_label(source_kind_t k);

// Works out the kind from the text alone. On SRC_NONE, err says what is wrong in plain words.
source_kind_t source_detect(const char *text, char *err, size_t errlen);
// Detects the kind, then checks the text fully for that kind. script_type is used for a bare xpub.
// Returns out->ok. out is large (about 1 KB): keep it off small stacks.
bool source_check(const char *text, const char *script_type, source_info_t *out);

// A number that changes whenever the source would scan differently (kind, text, address type).
uint32_t source_key(const source_cfg_t *s);

// What a Liquid wallet says while no Liquid node is set.
#define LIQUID_NEEDS_NODE "Add your Liquid node on the Mempool tab."
