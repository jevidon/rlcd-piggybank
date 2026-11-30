// Panel driver. Init sequence and pixel packing follow Waveshare's factory example for the ESP32-S3-RLCD-4.2.
#include "st7305.h"
#include "board.h"
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#define PANEL_BYTES 15000   // 400 * 300 / 8

static esp_lcd_panel_io_handle_t s_io;
static uint8_t *s_panel;          // packed in the panel's own layout
static uint8_t *s_shown;          // last picture, one byte per pixel, after invert
static SemaphoreHandle_t s_mtx;

static void cmd(uint8_t reg, const uint8_t *data, size_t n)
{
    esp_lcd_panel_io_tx_param(s_io, reg, data, n);
}
#define CMD(reg, ...) do { const uint8_t d_[] = {__VA_ARGS__}; cmd(reg, d_, sizeof d_); } while (0)

static void bus_init(void)
{
    s_mtx = xSemaphoreCreateMutex();
    s_panel = heap_caps_malloc(PANEL_BYTES, MALLOC_CAP_DMA);
    s_shown = heap_caps_calloc(1, 400 * 300, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(s_panel && s_shown);
    memset(s_panel, 0xFF, PANEL_BYTES);

    spi_bus_config_t bus = {
        .mosi_io_num = PIN_LCD_MOSI, .miso_io_num = -1, .sclk_io_num = PIN_LCD_SCK,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 32768,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_spi_config_t io = {
        .dc_gpio_num = PIN_LCD_DC, .cs_gpio_num = PIN_LCD_CS, .pclk_hz = 10 * 1000 * 1000,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8, .spi_mode = 0, .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI3_HOST, &io, &s_io));
}

void st7305_init(void)
{
    bus_init();
    gpio_config_t rst = { .mode = GPIO_MODE_OUTPUT, .pin_bit_mask = 1ULL << PIN_LCD_RST, .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&rst);
    gpio_set_level(PIN_LCD_RST, 1); vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(PIN_LCD_RST, 0); vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_LCD_RST, 1); vTaskDelay(pdMS_TO_TICKS(50));

    CMD(0xD6, 0x17, 0x02);                 // NVM load control
    CMD(0xD1, 0x01);                       // booster enable
    CMD(0xC0, 0x11, 0x04);                 // gate voltage
    CMD(0xC1, 0x41, 0x41, 0x41, 0x41);     // VSHP
    CMD(0xC2, 0x19, 0x19, 0x19, 0x19);     // VSLP
    CMD(0xC4, 0x41, 0x41, 0x41, 0x41);     // VSHN
    CMD(0xC5, 0x19, 0x19, 0x19, 0x19);     // VSLN
    CMD(0xD8, 0xA6, 0xE9);                 // oscillator
    CMD(0xB2, 0x05);                       // frame rate
    CMD(0xB3, 0xE5, 0xF6, 0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45);
    CMD(0xB4, 0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45);
    CMD(0x62, 0x32, 0x03, 0x1F);
    CMD(0xB7, 0x13);
    CMD(0xB0, 0x64);
    cmd(0x11, NULL, 0);                    // sleep out
    vTaskDelay(pdMS_TO_TICKS(200));
    CMD(0xC9, 0x00);
    CMD(0x36, 0x48);                       // memory access control
    CMD(0x3A, 0x11);                       // 1 bit per pixel
    CMD(0xB9, 0x20);
    CMD(0xB8, 0x29);
    cmd(0x21, NULL, 0);                    // inversion on
    CMD(0x2A, 0x12, 0x2A);
    CMD(0x2B, 0x00, 0xC7);
    CMD(0x35, 0x00);
    CMD(0xD0, 0xFF);
    cmd(0x38, NULL, 0);                    // high power mode
    cmd(0x29, NULL, 0);                    // display on
}

static inline void panel_set(int px, int py, bool white)
{
    // (px,py) in the panel's own frame, 300 wide by 400 tall
    uint32_t index = (uint32_t)(py >> 1) * 75 + (px >> 2);
    uint8_t mask = 1 << (7 - (((px & 3) << 1) | (py & 1)));
    if (white) s_panel[index] |= mask; else s_panel[index] &= ~mask;
}

void st7305_show(const uint8_t *px, int w, int h, bool flip, bool invert)
{
    if (w != 400 || h != 300) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t ink = px[y * w + x] ? 1 : 0;
            if (invert) ink ^= 1;
            s_shown[y * w + x] = ink;
            int fx = flip ? w - 1 - x : x, fy = flip ? h - 1 - y : y;
            panel_set(299 - fy, fx, !ink);   // the panel's own frame is 300 x 400: the picture is turned a quarter
        }
    }
    CMD(0x2A, 0x12, 0x2A);
    CMD(0x2B, 0x00, 0xC7);
    cmd(0x2C, NULL, 0);
    esp_lcd_panel_io_tx_color(s_io, -1, s_panel, PANEL_BYTES);
    xSemaphoreGive(s_mtx);
}

size_t st7305_bmp(uint8_t **out)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    int w = 400, h = 300, row = ((w + 31) / 32) * 4;
    size_t size = 62 + (size_t)row * h;
    uint8_t *b = heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b) { xSemaphoreGive(s_mtx); *out = NULL; return 0; }
    b[0] = 'B'; b[1] = 'M';
    b[2] = size; b[3] = size >> 8; b[4] = size >> 16;
    b[10] = 62;
    b[14] = 40;
    b[18] = w; b[19] = w >> 8;
    b[22] = h; b[23] = h >> 8;
    b[26] = 1; b[28] = 1;
    b[34] = (row * h); b[35] = (row * h) >> 8; b[36] = (row * h) >> 16;
    b[46] = 2;
    // palette (B,G,R,0): 0 = LCD background, 1 = LCD ink
    b[54] = 0xAD; b[55] = 0xBE; b[56] = 0xB7;
    b[58] = 0x1C; b[59] = 0x22; b[60] = 0x1D;
    for (int y = 0; y < h; y++) {
        uint8_t *line = b + 62 + (size_t)(h - 1 - y) * row;
        const uint8_t *src = s_shown + y * w;
        for (int x = 0; x < w; x++) if (src[x]) line[x >> 3] |= 0x80 >> (x & 7);
    }
    xSemaphoreGive(s_mtx);
    *out = b;
    return size;
}

/* ---------- deep sleep with the picture kept (0.5.0) ----------
   The panel stays powered while the chip sleeps (VCC3V3 is not switched). Before the chip sleeps the panel goes
   from high power mode to low power mode, which keeps showing its frame memory at a 1 Hz refresh, and its
   control lines are held: RESET high (a low level would reset it and lose the picture), CS high (so nothing on
   the other lines reaches it), DC, SCK and SDA low. After the wake it is not reset or set up again: the lines
   are taken back at the same levels and it returns to high power mode for drawing. The mode switches follow
   section 7.11 of the ST7305 datasheet (V0.2): HPM to LPM: voltage settings, 20 ms, LPM (39h), 100 ms;
   LPM to HPM: HPM (38h), 300 ms, voltage settings, 20 ms. This board uses the same voltages in both modes. */
static const struct { int pin, level; } HELD[] = {
    { PIN_LCD_RST, 1 }, { PIN_LCD_CS, 1 }, { PIN_LCD_DC, 0 }, { PIN_LCD_SCK, 0 }, { PIN_LCD_MOSI, 0 },
};

static void voltages(void)
{
    CMD(0xC1, 0x41, 0x41, 0x41, 0x41);     // VSHP
    CMD(0xC2, 0x19, 0x19, 0x19, 0x19);     // VSLP
    CMD(0xC4, 0x41, 0x41, 0x41, 0x41);     // VSHN
    CMD(0xC5, 0x19, 0x19, 0x19, 0x19);     // VSLN
    CMD(0xC9, 0x00);                       // source voltage select
}

void st7305_resume(void)
{
    // RESET first: the same level as plain GPIO, then the hold can go without a glitch
    gpio_set_level(PIN_LCD_RST, 1);
    gpio_config_t rst = { .mode = GPIO_MODE_OUTPUT, .pin_bit_mask = 1ULL << PIN_LCD_RST, .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&rst);
    gpio_set_level(PIN_LCD_RST, 1);
    gpio_hold_dis(PIN_LCD_RST);
    bus_init();                                        // SPI takes CS, SCK and SDA, and DC, at their idle levels
    for (size_t i = 1; i < sizeof HELD / sizeof HELD[0]; i++) gpio_hold_dis(HELD[i].pin);
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    cmd(0x38, NULL, 0);                    // high power mode
    vTaskDelay(pdMS_TO_TICKS(300));
    voltages();
    vTaskDelay(pdMS_TO_TICKS(20));
    CMD(0xB2, 0x05);                       // frame rate as set up at power on
    xSemaphoreGive(s_mtx);
}

void st7305_sleep(void)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);  // not given back: the chip sleeps next
    CMD(0xB2, 0x02);                       // low power mode at 1 Hz (high power mode stays 16 Hz)
    voltages();
    vTaskDelay(pdMS_TO_TICKS(20));
    cmd(0x39, NULL, 0);                    // low power mode
    vTaskDelay(pdMS_TO_TICKS(100));
    for (size_t i = 0; i < sizeof HELD / sizeof HELD[0]; i++) {
        gpio_set_level(HELD[i].pin, HELD[i].level);
        gpio_set_direction(HELD[i].pin, GPIO_MODE_OUTPUT);   // a plain output now, no longer the SPI's
        gpio_set_level(HELD[i].pin, HELD[i].level);
        gpio_hold_en(HELD[i].pin);
    }
    gpio_deep_sleep_hold_en();
}
