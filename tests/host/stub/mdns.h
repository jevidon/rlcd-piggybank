#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef struct { uint32_t addr; } esp_ip4_addr_t;
static inline esp_err_t mdns_query_a(const char *name, uint32_t timeout, esp_ip4_addr_t *a) { (void)name; (void)timeout; (void)a; return ESP_FAIL; }
