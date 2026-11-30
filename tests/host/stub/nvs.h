#pragma once
// Host stand-in for NVS: one in-memory blob per key, which tests can fill and read back.
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef int nvs_handle_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;
esp_err_t nvs_open(const char *ns, nvs_open_mode_t m, nvs_handle_t *h);
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *v, size_t *l);
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t l);
esp_err_t nvs_commit(nvs_handle_t h);
void nvs_close(nvs_handle_t h);
// test helpers
void host_nvs_put(const char *key, const char *text);   // NULL text removes the key
const char *host_nvs_text(const char *key);              // NULL when not set
