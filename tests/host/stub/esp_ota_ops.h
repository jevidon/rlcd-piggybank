#pragma once
#include <stddef.h>
#include "esp_err.h"
typedef struct { size_t size; } esp_partition_t;
typedef int esp_ota_handle_t;
#define OTA_SIZE_UNKNOWN 0xffffffff
static inline const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *p) { (void)p; return NULL; }
static inline esp_err_t esp_ota_begin(const esp_partition_t *p, size_t s, esp_ota_handle_t *h) { (void)p; (void)s; (void)h; return ESP_FAIL; }
static inline esp_err_t esp_ota_write(esp_ota_handle_t h, const void *d, size_t n) { (void)h; (void)d; (void)n; return ESP_FAIL; }
static inline esp_err_t esp_ota_end(esp_ota_handle_t h) { (void)h; return ESP_FAIL; }
static inline esp_err_t esp_ota_abort(esp_ota_handle_t h) { (void)h; return ESP_OK; }
static inline esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p) { (void)p; return ESP_FAIL; }
