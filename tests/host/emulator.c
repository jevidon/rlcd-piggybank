// A stand-in device on this computer: the firmware's own web.c, config.c, sync.c, faces.c and mempool.c,
// served over plain HTTP, syncing against a (stand-in) mempool server. For trying the dashboard against the
// real request handlers without touching a board.
//
//   emulator PORT [MEMPOOL_URL [SETTINGS.json]]
//
// SETTINGS.json, when given, is loaded as if it were what the device had stored (the 0.1.0 fixtures work).
// Extra routes for tests: GET /mock/posts lists every POST /api/config body sent without the header
// "X-Other-Client"; requests with that header play "another page".
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#include "esp_http_server.h"
#include "config.h"
#include "sync.h"
#include "faces.h"
#include "gfx.h"
#include "net.h"
#include "nvs.h"
#include "btc.h"
#include "liquid.h"
#include "lsync.h"
#include "web.h"

int host_verbose;
uint32_t host_task_wait(uint32_t ms);

/* ---------- the panel ---------- */
static pthread_mutex_t s_px_mtx = PTHREAD_MUTEX_INITIALIZER;
static uint8_t s_px[400 * 400];
static int s_w = 400, s_h = 300;
static bool s_inv;
void st7305_init(void) {}
void st7305_show(const uint8_t *px, int w, int h, bool flip, bool invert)
{
    (void)flip;
    pthread_mutex_lock(&s_px_mtx);
    memcpy(s_px, px, (size_t)w * h);
    s_w = w; s_h = h; s_inv = invert;
    pthread_mutex_unlock(&s_px_mtx);
}
size_t st7305_bmp(uint8_t **out)
{
    pthread_mutex_lock(&s_px_mtx);
    int w = s_w, h = s_h, row = (w * 3 + 3) & ~3;
    size_t size = 54 + (size_t)row * h;
    uint8_t *b = calloc(1, size);
    b[0] = 'B'; b[1] = 'M';
    uint32_t v32[] = { (uint32_t)size, 0, 54, 40, (uint32_t)w, (uint32_t)h };
    memcpy(b + 2, v32, sizeof v32);
    uint16_t v16[] = { 1, 24 };
    memcpy(b + 26, v16, sizeof v16);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            bool ink = s_px[y * w + x] != 0;
            if (s_inv) ink = !ink;
            uint8_t *p = b + 54 + (size_t)(h - 1 - y) * row + x * 3;
            if (ink) { p[0] = 0x1C; p[1] = 0x22; p[2] = 0x1D; } else { p[0] = 0xAD; p[1] = 0xBE; p[2] = 0xB7; }
        }
    pthread_mutex_unlock(&s_px_mtx);
    *out = b;
    return size;
}

/* ---------- the rest of the board ---------- */
void net_apply_identity(void) {}
void net_apply_wifi(void) {}
void net_scan(cJSON *arr)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "ssid", "HomeNet");
    cJSON_AddNumberToObject(o, "rssi", -52);
    cJSON_AddBoolToObject(o, "secure", true);
    cJSON_AddItemToArray(arr, o);
}

/* ---------- a minimal one-request-at-a-time HTTP server, like the device's ---------- */
typedef struct {
    int fd;
    char head[8192];
    char *body;                 // bytes of the body already read with the head
    size_t have, used;
    char status[40], type[64], extra[512];
} conn_t;

static httpd_uri_t s_routes[32];
static int s_nroutes;
static char *s_posts;           // JSON array text of the page's POST /api/config bodies
static pthread_mutex_t s_post_mtx = PTHREAD_MUTEX_INITIALIZER;

esp_err_t httpd_start(httpd_handle_t *h, const httpd_config_t *cfg) { (void)cfg; *h = (httpd_handle_t)1; return ESP_OK; }
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u) { (void)h; s_routes[s_nroutes++] = *u; return ESP_OK; }

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t len)
{
    conn_t *c = r->aux;
    size_t fl = strlen(field);
    for (char *p = strstr(c->head, "\r\n"); p && p[2]; p = strstr(p + 2, "\r\n")) {
        if (!strncasecmp(p + 2, field, fl) && p[2 + fl] == ':') {
            const char *v = p + 3 + fl;
            while (*v == ' ') v++;
            const char *e = strstr(v, "\r\n");
            size_t n = e ? (size_t)(e - v) : strlen(v);
            if (n >= len) n = len - 1;
            memcpy(val, v, n);
            val[n] = 0;
            return ESP_OK;
        }
    }
    return ESP_FAIL;
}
int httpd_req_recv(httpd_req_t *r, char *buf, size_t len)
{
    conn_t *c = r->aux;
    if (c->used < c->have) {
        size_t n = c->have - c->used < len ? c->have - c->used : len;
        memcpy(buf, c->body + c->used, n);
        c->used += n;
        return (int)n;
    }
    ssize_t n = recv(c->fd, buf, len, 0);
    return n > 0 ? (int)n : -1;
}
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { snprintf(((conn_t *)r->aux)->status, 40, "%s", s); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { snprintf(((conn_t *)r->aux)->type, 64, "%s", t); return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *f, const char *v)
{
    conn_t *c = r->aux;
    size_t l = strlen(c->extra);
    snprintf(c->extra + l, sizeof c->extra - l, "%s: %s\r\n", f, v);
    return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, long len)
{
    conn_t *c = r->aux;
    if (len < 0) len = (long)strlen(buf);
    char h[1024];
    int n = snprintf(h, sizeof h, "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %ld\r\n%sConnection: close\r\n\r\n",
                     c->status, c->type, len, c->extra);
    send(c->fd, h, n, 0);
    for (long off = 0; off < len;) { ssize_t k = send(c->fd, buf + off, len - off, 0); if (k <= 0) break; off += k; }
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { return httpd_resp_send(r, s, (long)strlen(s)); }
esp_err_t httpd_resp_send_500(httpd_req_t *r) { httpd_resp_set_status(r, "500 Internal Server Error"); return httpd_resp_sendstr(r, "error"); }

static void serve(int fd)
{
    conn_t *c = calloc(1, sizeof *c);
    c->fd = fd;
    strcpy(c->status, "200 OK");
    strcpy(c->type, "text/html");
    size_t got = 0;
    char *end = NULL;
    while (got < sizeof c->head - 1 && !(end = strstr(c->head, "\r\n\r\n"))) {
        ssize_t n = recv(fd, c->head + got, sizeof c->head - 1 - got, 0);
        if (n <= 0) break;
        got += n;
        c->head[got] = 0;
    }
    if (!end) { close(fd); free(c); return; }
    c->body = end + 4;
    c->have = got - (size_t)(c->body - c->head);
    *end = 0;
    char method[8] = "", uri[512] = "";
    sscanf(c->head, "%7s %511s", method, uri);
    httpd_req_t req = { .uri = uri, .method = !strcmp(method, "POST") ? HTTP_POST : HTTP_GET, .aux = c };
    char cl[24];
    if (httpd_req_get_hdr_value_str(&req, "Content-Length", cl, sizeof cl) == ESP_OK) req.content_len = strtoul(cl, NULL, 10);
    char path[512];
    snprintf(path, sizeof path, "%s", uri);
    char *q = strchr(path, '?');
    if (q) *q = 0;
    char other[8];
    bool from_other = httpd_req_get_hdr_value_str(&req, "X-Other-Client", other, sizeof other) == ESP_OK;
    if (!strcmp(path, "/mock/posts")) {
        strcpy(c->type, "application/json");
        pthread_mutex_lock(&s_post_mtx);
        httpd_resp_sendstr(&req, s_posts);
        pthread_mutex_unlock(&s_post_mtx);
    } else {
        int i;
        for (i = 0; i < s_nroutes; i++)
            if (s_routes[i].method == req.method && !strcmp(s_routes[i].uri, path)) break;
        if (i == s_nroutes) { httpd_resp_set_status(&req, "404 Not Found"); httpd_resp_sendstr(&req, "not found"); }
        else {
            if (req.method == HTTP_POST && !strcmp(path, "/api/config") && !from_other) {
                // keep a copy of what the page sent: read the whole body now, the handler reads it from c->body
                while (c->have < req.content_len) {
                    size_t off = (size_t)(c->body - c->head);
                    if (off + req.content_len + 1 > sizeof c->head) break;
                    ssize_t n = recv(fd, c->body + c->have, req.content_len - c->have, 0);
                    if (n <= 0) break;
                    c->have += n;
                }
                c->body[c->have] = 0;
                if (c->have == req.content_len) {
                pthread_mutex_lock(&s_post_mtx);
                size_t l = strlen(s_posts);
                char *np = realloc(s_posts, l + c->have + 3);
                if (np) { s_posts = np; snprintf(s_posts + l - 1, c->have + 4, "%s%s]", l > 2 ? "," : "", c->body); }
                pthread_mutex_unlock(&s_post_mtx);
                }
            }
            s_routes[i].handler(&req);
        }
    }
    close(fd);
    free(c);
}

/* ---------- the tasks ---------- */
static void *sync_thread(void *a)
{
    (void)a;
    bool full = true;
    for (;;) {
        uint32_t wait = sync_step(full);
        full = (host_task_wait(wait) & 1) != 0;
    }
    return NULL;
}
static void *ui_thread(void *a)
{
    (void)a;
    config_t *c = calloc(1, sizeof *c);
    app_state_t *s = calloc(1, sizeof *s);
    for (;;) {
        net_info_t n;
        config_snapshot(c);
        sync_get(s);
        net_get_info(&n);
        faces_render(c, s, &n, 82);
        usleep(500000);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    int port = argc > 1 ? atoi(argv[1]) : 18780;
    const char *mempool = argc > 2 ? argv[2] : "";
    signal(SIGPIPE, SIG_IGN);
    setenv("TZ", "UTC0", 1);
    host_verbose = getenv("VERBOSE") != NULL;
    s_posts = strdup("[]");
    if (argc > 3) {
        FILE *f = fopen(argv[3], "rb");
        if (!f) { fprintf(stderr, "cannot open %s\n", argv[3]); return 1; }
        static char b[65536];
        size_t n = fread(b, 1, sizeof b - 1, f);
        fclose(f);
        b[n] = 0;
        host_nvs_put("cfg", b);
    }
    config_init();
    btc_init();
    liquid_init();
    gfx_init();
    if (mempool[0]) {
        char doc[400];
        snprintf(doc, sizeof doc, "{\"mempool\":{\"url\":\"%s\"}}", mempool);
        cJSON *j = cJSON_Parse(doc);
        char err[200];
        config_change_t ch;
        config_apply_json(j, err, sizeof err, &ch);
        cJSON_Delete(j);
    }
    lsync_init();
    sync_init();
    web_start();
    pthread_t t1, t2;
    pthread_create(&t1, NULL, sync_thread, NULL);
    pthread_create(&t2, NULL, ui_thread, NULL);

    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 16)) { perror("bind"); return 1; }
    fprintf(stderr, "emulator: http://127.0.0.1:%d (mempool %s)\n", port, mempool[0] ? mempool : "as stored");
    for (;;) {
        int fd = accept(s, NULL, NULL);
        if (fd >= 0) serve(fd);
    }
}
