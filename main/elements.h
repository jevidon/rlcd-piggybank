#pragma once
// Client for an Elements Core (Liquid) node's JSON-RPC interface over HTTP with basic auth.
// See docs/liquid-elements-rpc.md for the calls and what the node answers.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct er_client er_client_t;

typedef struct {
    int http;          // HTTP status of the last call, -1 when there was no HTTP answer
    int code;          // JSON-RPC error code, 0 when the call worked or the node sent none
    size_t bytes;      // size of the answer
    bool too_large;    // the answer was bigger than allowed and was not read
} er_status_t;

// url is what the owner typed (http://host:7041, a path is allowed). Returns NULL and fills err when it is
// not usable. user and pass may be empty (no Authorization header then).
er_client_t *er_open(const char *url, const char *user, const char *pass, char *err, size_t errlen);
void er_close(er_client_t *c);

// One call. params is the JSON text of the params array ("[]" when none). On success *result is the
// "result" member (caller cJSON_Deletes it; it may be a JSON null). On failure err holds a plain-English
// reason that includes the node's own message, and st says what happened. timeout_s bounds the whole call.
// amounts_as_text: numbers after "amount" and "value" keys reach the caller as strings, so that amounts
// can be read as exact decimals (use er_sats()).
// Each call is logged as method, HTTP status, size and time; never credentials or parameters.
bool er_call(er_client_t *c, const char *method, const char *params, int timeout_s, bool amounts_as_text,
             cJSON **result, char *err, size_t errlen, er_status_t *st);

// A call whose result is one long hex string (getrawtransaction): decoded in place into bytes in a buffer
// the client owns, valid until the next call. Answers longer than max_bytes * 2 + 256 are not read.
bool er_call_hex(er_client_t *c, const char *method, const char *params, int timeout_s, size_t max_bytes,
                 const uint8_t **bytes, size_t *len, char *err, size_t errlen, er_status_t *st);

// How far a syncing node is, from its getblockchaininfo result: *permille from "verificationprogress" when
// present and between 0 and 1 (else -1), *block from "blocks" (else -1), and words for people:
// "68.2% done, at block 280,781" or "at block 280,781". The header count is never used as the goal: while
// headers are still downloading it is far below the real chain height.
void er_sync_progress(const cJSON *bci, int *permille, int *block, char *words, size_t n);

// While quiet, calls are not logged (for repeated polls; the caller logs once instead).
void er_quiet(er_client_t *c, bool quiet);

// "0.00100000" (or a JSON number) -> 100000 sats, exactly. False when it is not a valid amount.
bool er_sats(const cJSON *v, int64_t *sats);
