// Small developer console on the USB serial port. Type a command and press Enter.
//   screen          dump what is on the panel as a base64 BMP
//   state           status: one @@SRC line per wallet source, then the @@STATE line with the totals
//   sync            refresh the balance now
//   demo on|off     show sample numbers instead of a real wallet (for layout work)
//   set {json}      apply settings, same shape as POST /api/config (wallets: source_add, source_update,
//                   source_remove, source_order)
//   sleep N         go to deep sleep for N seconds now, even with USB connected (the port drops and comes
//                   back after the wake), to try the sleep: the panel must keep its picture through it
//   sleep N refresh the same, and the wake runs exactly as a timer refresh on battery (USB or not, whatever
//                   the settings) for that one wake; then 5 s asleep and awake again, to read sleeplog
//   sleeplog        the last wakes: cause, time asleep, battery, Wi-Fi join time, how long each stayed awake,
//                   the wallets checked; and the log lines of the last refresh or face wake
#include "console.h"
#include "config.h"
#include "sync.h"
#include "power.h"
#include "net.h"
#include "st7305.h"
#include "app.h"
#include "util.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "mbedtls/base64.h"

static char s_line[4096];

static void cmd_screen(void)
{
    uint8_t *bmp = NULL;
    size_t n = st7305_bmp(&bmp);
    if (!n) { printf("@@ERR no screen\n"); return; }
    size_t cap = n * 4 / 3 + 8, out = 0;
    unsigned char *b64 = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (b64 && mbedtls_base64_encode(b64, cap, &out, bmp, n) == 0) {
        printf("@@BMP %u\n", (unsigned)n);
        for (size_t i = 0; i < out; i += 100) {
            fwrite(b64 + i, 1, out - i < 100 ? out - i : 100, stdout);
            fputc('\n', stdout);
        }
        printf("@@END\n");
    }
    free(b64);
    free(bmp);
}

static void cmd_state(void)
{
    app_state_t *s = heap_caps_malloc(sizeof *s, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    config_t *c = heap_caps_malloc(sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s || !c) { free(s); free(c); return; }
    config_snapshot(c);
    sync_get(s);
    net_info_t n;
    net_get_info(&n);
    sync_totals_t t;
    sync_totals(c, s, &t);
    for (int i = 0; i < c->nsources; i++) {
        const src_state_t *r = sync_result(c, s, i);
        printf("@@SRC id=%d kind=%s label=\"%s\" status=%s confirmed=%lld pending=%lld checked=%d used=%d error=\"%s\"\n",
               c->sources[i].id, c->sources[i].kind, c->sources[i].label, r ? sync_source_status_name(r->status) : "waiting",
               r && r->have_data ? (long long)r->confirmed : 0LL, r && r->have_data ? (long long)r->pending : 0LL,
               r && r->have_data ? r->checked : 0, r && r->have_data ? r->used : 0, r ? r->error : "");
    }
    printf("@@STATE status=%s error=\"%s\" wallet_ok=%d have_data=%d sources=%d confirmed=%lld pending=%lld checked=%d used=%d tip=%d price=%.2f wifi=%d ip=%s ap=%d\n",
           sync_status_name(s->status), s->error, s->wallet_ok, s->have_data, c->nsources, (long long)t.confirmed, (long long)t.pending,
           t.checked, t.used, s->tip, s->price, n.connected, n.ip, n.setup_ap);
    free(s);
    free(c);
}

static void cmd_set(const char *json)
{
    cJSON *j = cJSON_Parse(json);
    if (!j) { printf("@@ERR not valid JSON\n"); return; }
    char err[200] = "";
    config_change_t ch;
    bool ok = config_apply_json(j, err, sizeof err, &ch);
    cJSON_Delete(j);
    if (!ok) { printf("@@ERR %s\n", err); return; }
    if (ch.net) net_apply_identity();
    if (ch.wifi) net_apply_wifi();
    if (ch.sync) sync_settings_changed();
    ui_request();
    if (ch.added_id) printf("@@OK id=%d\n", ch.added_id);
    else printf("@@OK\n");
}

static void handle(char *line)
{
    if (!strcmp(line, "screen")) cmd_screen();
    else if (!strcmp(line, "state")) cmd_state();
    else if (!strcmp(line, "sync")) { sync_request(); printf("@@OK\n"); }
    else if (!strcmp(line, "demo on")) { sync_demo(true); printf("@@OK\n"); }
    else if (!strcmp(line, "demo off")) { sync_demo(false); printf("@@OK\n"); }
    else if (!strncmp(line, "set ", 4)) cmd_set(line + 4);
    else if (!strncmp(line, "sleep ", 6)) power_sleep_test(atoi(line + 6), strstr(line + 6, "refresh") != NULL);
    else if (!strcmp(line, "sleeplog")) { power_print_log(); printf("@@OK\n"); }
    else printf("@@ERR unknown command. Try: screen, state, sync, demo on, demo off, set {json}, sleep SECONDS [refresh], sleeplog\n");
    fflush(stdout);
}

static void console_task(void *arg)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.rx_buffer_size = 4096;
    cfg.tx_buffer_size = 4096;
    if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) { vTaskDelete(NULL); return; }
    usb_serial_jtag_vfs_use_driver();
    size_t n = 0;
    for (;;) {
        uint8_t ch;
        if (usb_serial_jtag_read_bytes(&ch, 1, pdMS_TO_TICKS(1000)) <= 0) continue;
        if (ch == '\n' || ch == '\r') {
            s_line[n] = 0;
            if (n) handle(s_line);
            n = 0;
        } else if (n < sizeof s_line - 1) {
            s_line[n++] = ch;
        }
    }
}

void console_start(void)
{
    xTaskCreate(console_task, "console", 6144, NULL, 2, NULL);
}
