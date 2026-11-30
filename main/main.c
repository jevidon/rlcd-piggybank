// Piggybank: a watch-only Bitcoin balance display for the Waveshare ESP32-S3-RLCD-4.2.
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "app.h"
#include "board.h"
#include "btc.h"
#include "config.h"
#include "console.h"
#include "faces.h"
#include "gfx.h"
#include "liquid.h"
#include "lsync.h"
#include "net.h"
#include "power.h"
#include "st7305.h"
#include "sync.h"
#include "util.h"
#include "web.h"

static TaskHandle_t s_ui;
static SemaphoreHandle_t s_draw;          // one picture at a time: the display task, or the power task's last one
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;

void ui_request(void)
{
    if (s_ui) xTaskNotifyGive(s_ui);
}

// Range-proof rewind needs about 40 KB of stack, more than app_main has, so the Liquid self-test
// runs on a short-lived task of its own with its stack in PSRAM.
static void liquid_selftest_task(void *arg)
{
    liquid_selftest();
    pb_log("liquid selftest: %u bytes of its %u-byte stack unused", (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned)LIQUID_UNBLIND_STACK);
    vTaskDeleteWithCaps(NULL);
}

static void battery_init(void)
{
    adc_oneshot_unit_init_cfg_t unit = { .unit_id = ADC_UNIT_1 };
    if (adc_oneshot_new_unit(&unit, &s_adc) != ESP_OK) { s_adc = NULL; return; }
    adc_oneshot_chan_cfg_t ch = { .bitwidth = ADC_BITWIDTH_12, .atten = ADC_ATTEN_DB_12 };
    adc_oneshot_config_channel(s_adc, BAT_ADC_CHANNEL, &ch);
    adc_cali_curve_fitting_config_t cal = { .unit_id = ADC_UNIT_1, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_12 };
    if (adc_cali_create_scheme_curve_fitting(&cal, &s_cali) != ESP_OK) s_cali = NULL;
}

void battery_read(int *mv, int *pct)
{
    *mv = 0; *pct = 0;
    if (!s_adc || !s_cali) return;
    int raw = 0, v = 0;
    if (adc_oneshot_read(s_adc, BAT_ADC_CHANNEL, &raw) != ESP_OK) return;
    adc_cali_raw_to_voltage(s_cali, raw, &v);
    *mv = v * 3;                               // the board divides the battery voltage by three
    int p = (*mv - 3000) * 100 / 1120;         // 3.0 V empty, 4.12 V full
    *pct = p < 0 ? 0 : p > 100 ? 100 : p;
}

void ui_render_state(const config_t *c, const app_state_t *s, const net_info_t *n)
{
    int mv, pct;
    xSemaphoreTake(s_draw, portMAX_DELAY);
    battery_read(&mv, &pct);
    faces_render(c, s, n, pct);
    xSemaphoreGive(s_draw);
    power_drawn();
}

static void ui_task(void *arg)
{
    config_t *c = heap_caps_calloc(1, sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    app_state_t *s = heap_caps_calloc(1, sizeof *s, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    for (;;) {
        net_info_t n;
        if (!power_quiet()) {                             // a refresh on battery draws once, when it is done
            config_snapshot(c);
            sync_get(s);
            net_get_info(&n);
            ui_render_state(c, s, &n);
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(60000));   // also redraw once a minute for signal and battery
        vTaskDelay(pdMS_TO_TICKS(40));                    // let a burst of changes settle into one redraw
    }
}

static void button_task(void *arg)
{
    static const char *faces[] = { "balance", "goal", "deposit", "stats", "price" };
    const int nfaces = sizeof faces / sizeof faces[0];
    gpio_config_t in = { .mode = GPIO_MODE_INPUT, .pin_bit_mask = (1ULL << PIN_KEY) | (1ULL << PIN_BOOT), .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&in);
    config_t *c = heap_caps_calloc(1, sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    bool was = false, long_done = false;
    int64_t down_at = 0;
    for (;;) {
        bool pressed = !gpio_get_level(PIN_KEY) || !gpio_get_level(PIN_BOOT);
        int64_t now = esp_timer_get_time() / 1000;
        if (pressed && !was) { down_at = now; long_done = false; }
        if (pressed && !long_done && now - down_at >= 2000) {
            long_done = true;
            pb_log("button: held, refreshing");
            sync_request();
            power_activity(true);                      // sleeping between refreshes: the dashboard opens for a while, as after a long-press wake
        }
        if (!pressed && was && !long_done && now - down_at >= 30) {
            config_snapshot(c);
            if (!strcmp(c->key_action, "refresh")) sync_request();
            else if (!strcmp(c->key_action, "privacy")) config_set_privacy(!c->privacy);
            else {
                int i = 0;
                while (i < nfaces && strcmp(faces[i], c->face) != 0) i++;
                config_set_face(faces[(i + 1) % nfaces]);
                sync_settings_changed();       // the Price face needs a price even with fiat off: the sync fetches it
            }
            ui_request();
        }
        was = pressed;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    config_init();
    battery_init();
    s_draw = xSemaphoreCreateMutex();
    {
        // why the chip is running, and what this wake does (sleeping between refreshes on battery, 0.5.0)
        config_t *c = heap_caps_malloc(sizeof *c, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        int mv, pct;
        config_snapshot(c);
        battery_read(&mv, &pct);                     // before the radio starts: the battery at rest
        power_early(c, mv, pct);
        free(c);
    }
    pw_run_t run = power_run();
    btc_init();
    liquid_init();
    gfx_init();
    if (power_panel_held()) st7305_resume();         // woken from our own sleep: the picture is still on the panel
    else st7305_init();
    pb_log("piggybank %s starting", FW_VERSION);
    sync_prepare();
    if (power_snapshot()) sync_restore(power_snapshot());
    if (run == PW_RUN_FACE || run == PW_RUN_LOW || run == PW_RUN_EMPTY) power_offline_run();   // no Wi-Fi; does not return

    net_init();
    lsync_init();
    sync_init();
    xTaskCreatePinnedToCore(ui_task, "ui", 16384, NULL, 3, &s_ui, 1);
    web_start();
    xTaskCreate(button_task, "button", 4096, NULL, 5, NULL);

    if (run != PW_RUN_REFRESH) {                     // a refresh on battery keeps its time awake short
        btc_selftest();
        xTaskCreateWithCaps(liquid_selftest_task, "lqtest", LIQUID_UNBLIND_STACK, NULL, 2, NULL, MALLOC_CAP_SPIRAM);
    }
    console_start();
    power_start();
}
