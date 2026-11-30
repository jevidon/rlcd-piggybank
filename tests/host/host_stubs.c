// Host implementations of the ESP-IDF pieces the firmware code needs, so main/*.c runs on a computer.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <curl/curl.h>
#include <unistd.h>
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "net.h"
#include "fx.h"
#include "app.h"

int host_verbose;
int host_ui_requests;
bool host_net_connected = true;
bool host_net_joining;                 // Wi-Fi not joined yet but still trying (net_info_t.joining)

/* ---------- FreeRTOS: task notifications, kept for whoever plays the task ---------- */
static pthread_mutex_t s_note_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_note_cv = PTHREAD_COND_INITIALIZER;
static uint32_t s_note_bits;
void host_task_notify(uint32_t bits)
{
    pthread_mutex_lock(&s_note_mtx);
    s_note_bits |= bits;
    pthread_cond_signal(&s_note_cv);
    pthread_mutex_unlock(&s_note_mtx);
}
// Waits up to ms for a notification; returns and clears the bits.
uint32_t host_task_wait(uint32_t ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
    pthread_mutex_lock(&s_note_mtx);
    while (!s_note_bits && pthread_cond_timedwait(&s_note_cv, &s_note_mtx, &ts) == 0) {}
    uint32_t b = s_note_bits;
    s_note_bits = 0;
    pthread_mutex_unlock(&s_note_mtx);
    return b;
}

/* ---------- FreeRTOS queues and tasks created "with caps" (run as threads) ---------- */
typedef struct { pthread_mutex_t m; pthread_cond_t cv; uint8_t *buf; uint32_t len, size, head, count; } hq_t;
QueueHandle_t xQueueCreate(uint32_t len, uint32_t size)
{
    hq_t *q = calloc(1, sizeof *q);
    pthread_mutex_init(&q->m, NULL);
    pthread_cond_init(&q->cv, NULL);
    q->buf = calloc(len, size);
    q->len = len;
    q->size = size;
    return q;
}
static void deadline(struct timespec *ts, TickType_t ms)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000;
    if (ts->tv_nsec >= 1000000000) { ts->tv_sec++; ts->tv_nsec -= 1000000000; }
}
BaseType_t xQueueSend(QueueHandle_t qh, const void *item, TickType_t wait)
{
    hq_t *q = qh;
    struct timespec ts;
    deadline(&ts, wait);
    pthread_mutex_lock(&q->m);
    while (q->count == q->len) {
        if (wait != portMAX_DELAY && pthread_cond_timedwait(&q->cv, &q->m, &ts)) { pthread_mutex_unlock(&q->m); return pdFALSE; }
        if (wait == portMAX_DELAY) pthread_cond_wait(&q->cv, &q->m);
    }
    memcpy(q->buf + ((q->head + q->count) % q->len) * q->size, item, q->size);
    q->count++;
    pthread_cond_broadcast(&q->cv);
    pthread_mutex_unlock(&q->m);
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t qh, void *item, TickType_t wait)
{
    hq_t *q = qh;
    struct timespec ts;
    deadline(&ts, wait);
    pthread_mutex_lock(&q->m);
    while (!q->count) {
        if (wait != portMAX_DELAY && pthread_cond_timedwait(&q->cv, &q->m, &ts)) { pthread_mutex_unlock(&q->m); return pdFALSE; }
        if (wait == portMAX_DELAY) pthread_cond_wait(&q->cv, &q->m);
    }
    memcpy(item, q->buf + q->head * q->size, q->size);
    q->head = (q->head + 1) % q->len;
    q->count--;
    pthread_cond_broadcast(&q->cv);
    pthread_mutex_unlock(&q->m);
    return pdTRUE;
}
typedef struct { TaskFunction_t fn; void *arg; } hstart_t;
static void *task_trampoline(void *a) { hstart_t s = *(hstart_t *)a; free(a); s.fn(s.arg); return NULL; }
BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, int prio,
                                           TaskHandle_t *h, int core, uint32_t caps)
{
    (void)name; (void)stack; (void)prio; (void)core; (void)caps;
    hstart_t *s = malloc(sizeof *s);
    s->fn = fn;
    s->arg = arg;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 2 * 1024 * 1024);       // the unblind worker needs about 40 KB
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    pthread_create(&t, &at, task_trampoline, s);
    if (h) *h = (TaskHandle_t)1;
    return pdPASS;
}
void vTaskDelay(TickType_t t) { usleep((useconds_t)t * 1000); }

/* ---------- FreeRTOS mutexes ---------- */
SemaphoreHandle_t host_mutex_create(void)
{
    pthread_mutex_t *m = malloc(sizeof *m);
    pthread_mutex_init(m, NULL);
    return m;
}
void host_mutex_take(SemaphoreHandle_t m) { pthread_mutex_lock((pthread_mutex_t *)m); }
void host_mutex_give(SemaphoreHandle_t m) { pthread_mutex_unlock((pthread_mutex_t *)m); }

const char *esp_err_to_name(esp_err_t e)
{
    switch (e) {
    case ESP_OK: return "ESP_OK";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    case ESP_ERR_HTTP_CONNECT: return "ESP_ERR_HTTP_CONNECT";
    default: return "ESP_FAIL";
    }
}

/* ---------- clock ---------- */
int64_t host_clock_skip_us;
int64_t esp_timer_get_time(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000 + host_clock_skip_us;
}

/* ---------- NVS: a few named blobs in memory ---------- */
#define HOST_NVS_KEYS 32
static struct { char key[16]; char *val; size_t len; } s_nvs[HOST_NVS_KEYS];
static pthread_mutex_t s_nvs_mtx = PTHREAD_MUTEX_INITIALIZER;

static int nvs_find(const char *k, bool make)
{
    for (int i = 0; i < HOST_NVS_KEYS; i++) if (s_nvs[i].val && !strcmp(s_nvs[i].key, k)) return i;
    if (!make) return -1;
    for (int i = 0; i < HOST_NVS_KEYS; i++) if (!s_nvs[i].val) { snprintf(s_nvs[i].key, sizeof s_nvs[i].key, "%s", k); return i; }
    return -1;
}
esp_err_t nvs_open(const char *ns, nvs_open_mode_t m, nvs_handle_t *h) { (void)ns; (void)m; *h = 1; return ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *v, size_t *l)
{
    (void)h;
    pthread_mutex_lock(&s_nvs_mtx);
    int i = nvs_find(k, false);
    esp_err_t e = ESP_ERR_NVS_NOT_FOUND;
    if (i >= 0) {
        if (v) memcpy(v, s_nvs[i].val, *l < s_nvs[i].len ? *l : s_nvs[i].len);
        *l = s_nvs[i].len;
        e = ESP_OK;
    }
    pthread_mutex_unlock(&s_nvs_mtx);
    return e;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *v, size_t l)
{
    (void)h;
    pthread_mutex_lock(&s_nvs_mtx);
    int i = nvs_find(k, true);
    if (i < 0) { pthread_mutex_unlock(&s_nvs_mtx); return ESP_ERR_NVS_NOT_ENOUGH_SPACE; }
    free(s_nvs[i].val);
    s_nvs[i].val = malloc(l);
    memcpy(s_nvs[i].val, v, l);
    s_nvs[i].len = l;
    pthread_mutex_unlock(&s_nvs_mtx);
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_flash_erase(void)
{
    for (int i = 0; i < HOST_NVS_KEYS; i++) { free(s_nvs[i].val); s_nvs[i].val = NULL; }
    return ESP_OK;
}
// The whole store to a file and back, so a test can play a reboot in a fresh process.
bool host_nvs_save(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    for (int i = 0; i < HOST_NVS_KEYS; i++) {
        if (!s_nvs[i].val) continue;
        uint32_t l = (uint32_t)s_nvs[i].len;
        fwrite(s_nvs[i].key, 1, sizeof s_nvs[i].key, f);
        fwrite(&l, 1, sizeof l, f);
        fwrite(s_nvs[i].val, 1, l, f);
    }
    fclose(f);
    return true;
}
bool host_nvs_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    nvs_flash_erase();
    char key[16];
    uint32_t l;
    while (fread(key, 1, sizeof key, f) == sizeof key && fread(&l, 1, sizeof l, f) == sizeof l) {
        char *v = malloc(l ? l : 1);
        if (fread(v, 1, l, f) != l) { free(v); break; }
        key[sizeof key - 1] = 0;
        nvs_set_blob(1, key, v, l);
        free(v);
    }
    fclose(f);
    return true;
}
void host_nvs_put(const char *key, const char *text)
{
    if (!text) {
        int i = nvs_find(key, false);
        if (i >= 0) { free(s_nvs[i].val); s_nvs[i].val = NULL; }
        return;
    }
    nvs_set_blob(1, key, text, strlen(text) + 1);
}
const char *host_nvs_text(const char *key)
{
    int i = nvs_find(key, false);
    return i >= 0 ? s_nvs[i].val : NULL;
}

/* ---------- esp_http_client on libcurl ---------- */
struct esp_http_client {
    CURL *curl;
    int method;
    char *post;
    char url[600];
    char hdr[6][260];
    int nhdr;
    http_event_handle_cb cb;
    void *user;
    int timeout_ms;
    long status;
};

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    static bool global;
    if (!global) { curl_global_init(CURL_GLOBAL_DEFAULT); global = true; }
    struct esp_http_client *h = calloc(1, sizeof *h);
    h->curl = curl_easy_init();
    snprintf(h->url, sizeof h->url, "%s", cfg->url);
    h->method = cfg->method;
    h->cb = cfg->event_handler;
    h->user = cfg->user_data;
    h->timeout_ms = cfg->timeout_ms;
    return h;
}
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t h)
{
    if (!h) return ESP_OK;
    curl_easy_cleanup(h->curl);
    free(h->post);
    free(h);
    return ESP_OK;
}
esp_err_t esp_http_client_set_method(esp_http_client_handle_t h, esp_http_client_method_t m) { h->method = m; return ESP_OK; }
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t h, const char *data, int len)
{
    free(h->post);
    h->post = malloc((size_t)len + 1);
    memcpy(h->post, data, (size_t)len);
    h->post[len] = 0;
    return ESP_OK;
}
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t h, int ms) { h->timeout_ms = ms; return ESP_OK; }
esp_err_t esp_http_client_set_url(esp_http_client_handle_t h, const char *url) { snprintf(h->url, sizeof h->url, "%s", url); return ESP_OK; }
esp_err_t esp_http_client_set_header(esp_http_client_handle_t h, const char *k, const char *v)
{
    size_t kl = strlen(k);
    for (int i = 0; i < h->nhdr; i++)
        if (!strncasecmp(h->hdr[i], k, kl) && h->hdr[i][kl] == ':') { snprintf(h->hdr[i], sizeof h->hdr[i], "%s: %s", k, v); return ESP_OK; }
    if (h->nhdr < 6) snprintf(h->hdr[h->nhdr++], sizeof h->hdr[0], "%s: %s", k, v);
    return ESP_OK;
}
static size_t on_body(char *p, size_t sz, size_t n, void *ud)
{
    struct esp_http_client *h = ud;
    esp_http_client_event_t e = { .event_id = HTTP_EVENT_ON_DATA, .client = h, .data = p, .data_len = (int)(sz * n), .user_data = h->user };
    if (h->cb) h->cb(&e);
    return sz * n;
}
esp_err_t esp_http_client_perform(esp_http_client_handle_t h)
{
    struct curl_slist *list = NULL;
    for (int i = 0; i < h->nhdr; i++) list = curl_slist_append(list, h->hdr[i]);
    curl_easy_setopt(h->curl, CURLOPT_URL, h->url);
    curl_easy_setopt(h->curl, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(h->curl, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(h->curl, CURLOPT_WRITEDATA, h);
    curl_easy_setopt(h->curl, CURLOPT_TIMEOUT_MS, (long)h->timeout_ms);
    curl_easy_setopt(h->curl, CURLOPT_NOSIGNAL, 1L);
    if (h->method == HTTP_METHOD_POST) {
        curl_easy_setopt(h->curl, CURLOPT_POST, 1L);
        curl_easy_setopt(h->curl, CURLOPT_POSTFIELDS, h->post ? h->post : "");
        curl_easy_setopt(h->curl, CURLOPT_POSTFIELDSIZE, (long)(h->post ? strlen(h->post) : 0));
    } else curl_easy_setopt(h->curl, CURLOPT_HTTPGET, 1L);
    CURLcode r = curl_easy_perform(h->curl);
    curl_slist_free_all(list);
    if (r == CURLE_OPERATION_TIMEDOUT) return ESP_ERR_HTTP_EAGAIN;
    if (r == CURLE_COULDNT_CONNECT || r == CURLE_COULDNT_RESOLVE_HOST) return ESP_ERR_HTTP_CONNECT;
    if (r != CURLE_OK) return ESP_FAIL;
    curl_easy_getinfo(h->curl, CURLINFO_RESPONSE_CODE, &h->status);
    return ESP_OK;
}
int esp_http_client_get_status_code(esp_http_client_handle_t h) { return (int)h->status; }

/* ---------- the rest of the device ---------- */
void net_get_info(net_info_t *out)
{
    memset(out, 0, sizeof *out);
    out->connected = host_net_connected;
    out->joining = !host_net_connected && host_net_joining;
    out->rssi = -58;
    strcpy(out->ssid, "HomeNet");          // made-up network name, as in the fixtures
    strcpy(out->hostname, "piggybank");
    strcpy(out->ip, "192.0.2.10");
}
bool fx_usd_rate(const char *base_url, const char *currency, double *rate, char *date, size_t datelen)
{
    (void)base_url; (void)currency; (void)date; (void)datelen;
    *rate = 0;
    return false;
}
const char *fx_last_error(void) { return "not on the host"; }
bool fx_fetch(const char *base_url, const char *currency, double *rate, char *date, size_t datelen, char *err, size_t errlen)
{
    (void)base_url; (void)currency; (void)rate; (void)date; (void)datelen;
    snprintf(err, errlen, "not on the host");
    return false;
}
void ui_request(void) { host_ui_requests++; }
void battery_read(int *mv, int *pct) { *mv = 0; *pct = 0; }
