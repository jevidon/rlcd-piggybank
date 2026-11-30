#pragma once
// Host stand-in for esp_http_server: just enough for main/web.c. The emulator (tests/host/emulator.c) serves it.
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"
#define HTTP_GET 1
#define HTTP_POST 3
#define HTTPD_SOCK_ERR_TIMEOUT -3
typedef void *httpd_handle_t;
typedef struct httpd_req {
    const char *uri;
    size_t content_len;
    int method;
    void *aux;                  // the emulator's connection
} httpd_req_t;
typedef struct {
    const char *uri;
    int method;
    esp_err_t (*handler)(httpd_req_t *r);
    void *user_ctx;
} httpd_uri_t;
typedef struct {
    int max_uri_handlers, stack_size, recv_wait_timeout, send_wait_timeout, server_port;
    bool lru_purge_enable;
} httpd_config_t;
#define HTTPD_DEFAULT_CONFIG() { .max_uri_handlers = 8, .stack_size = 4096, .recv_wait_timeout = 5, .send_wait_timeout = 5, .server_port = 80 }
esp_err_t httpd_start(httpd_handle_t *h, const httpd_config_t *cfg);
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t len);
int httpd_req_recv(httpd_req_t *r, char *buf, size_t len);
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status);
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type);
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value);
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, long len);
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *str);
esp_err_t httpd_resp_send_500(httpd_req_t *r);
