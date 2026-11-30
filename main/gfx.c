#include "gfx.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "qrcode.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#define STBTT_malloc(x, u) ((void)(u), heap_caps_malloc_prefer((x), 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT))
#define STBTT_free(x, u)   ((void)(u), free(x))
#include "stb_truetype.h"

extern const uint8_t bc_bold_start[]   asm("_binary_bc_bold_ttf_start");
extern const uint8_t bc_semi_start[]   asm("_binary_bc_semi_ttf_start");
extern const uint8_t mono_semi_start[] asm("_binary_mono_semi_ttf_start");

#define MAXW 400
#define MAXH 300
#define GLYPH_MAX 220
// Coverage (0-255) above which a pixel becomes ink. Small text gets a lower bar so thin strokes survive.
#define INK_THRESHOLD(size) ((size) < 24 ? 78 : 105)

static uint8_t *s_px;
static int s_w = 400, s_h = 300;
static stbtt_fontinfo s_font[3];
static uint8_t *s_glyph;

#ifdef GFX_RECORD
gfx_item_t gfx_items[GFX_ITEMS_MAX];
int gfx_nitems;
static int s_rec_off;          // inside a pig or a QR code: those are recorded as one shape
static void record(int kind, int x0, int y0, int x1, int y1, int c, float size, const char *s)
{
    if (s_rec_off || gfx_nitems >= GFX_ITEMS_MAX) return;
    gfx_item_t *it = &gfx_items[gfx_nitems++];
    it->kind = kind; it->x0 = x0; it->y0 = y0; it->x1 = x1; it->y1 = y1; it->c = c; it->size = size;
    snprintf(it->s, sizeof it->s, "%s", s ? s : "");
}
#define RECORD(...) record(__VA_ARGS__)
#define RECORD_OFF(on) (s_rec_off += (on) ? 1 : -1)
#else
#define RECORD(...) ((void)0)
#define RECORD_OFF(on) ((void)0)
#endif

void gfx_init(void)
{
    s_px = heap_caps_calloc(1, MAXW * MAXH, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_glyph = heap_caps_malloc(GLYPH_MAX * GLYPH_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(s_px && s_glyph);
    stbtt_InitFont(&s_font[FONT_BOLD], bc_bold_start, 0);
    stbtt_InitFont(&s_font[FONT_SEMI], bc_semi_start, 0);
    stbtt_InitFont(&s_font[FONT_MONO], mono_semi_start, 0);
}

void gfx_begin(int w, int h)
{
    if (w > MAXW || h > MAXH || w < 1 || h < 1) { w = MAXW; h = MAXH; }
    s_w = w; s_h = h;
    memset(s_px, 0, MAXW * MAXH);
#ifdef GFX_RECORD
    gfx_nitems = 0;
#endif
}
int gfx_w(void) { return s_w; }
int gfx_h(void) { return s_h; }
const uint8_t *gfx_pixels(void) { return s_px; }

void gfx_px(int x, int y, int c)
{
    if (x < 0 || y < 0 || x >= s_w || y >= s_h) return;
    s_px[y * s_w + x] = c ? 1 : 0;
}

void gfx_fill(int x, int y, int w, int h, int c)
{
    if (w > 0 && h > 0) RECORD(GI_FILL, x, y, x + w - 1, y + h - 1, c, 0, NULL);
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++) gfx_px(xx, yy, c);
}

void gfx_frame(int x, int y, int w, int h, int c)
{
    gfx_fill(x, y, w, 1, c);
    gfx_fill(x, y + h - 1, w, 1, c);
    gfx_fill(x, y, 1, h, c);
    gfx_fill(x + w - 1, y, 1, h, c);
}

void gfx_disc(float cx, float cy, float r, int c)
{
    RECORD(GI_SHAPE, (int)floorf(cx - r), (int)floorf(cy - r), (int)ceilf(cx + r), (int)ceilf(cy + r), c, 0, "disc");
    for (int y = (int)floorf(cy - r); y <= (int)ceilf(cy + r); y++)
        for (int x = (int)floorf(cx - r); x <= (int)ceilf(cx + r); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            if (dx * dx + dy * dy <= r * r) gfx_px(x, y, c);
        }
}

void gfx_ring(float cx, float cy, float r, float t, int c)
{
    float ro = r + t / 2, ri = r - t / 2;
    for (int y = (int)floorf(cy - ro); y <= (int)ceilf(cy + ro); y++)
        for (int x = (int)floorf(cx - ro); x <= (int)ceilf(cx + ro); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = dx * dx + dy * dy;
            if (d <= ro * ro && d >= ri * ri) gfx_px(x, y, c);
        }
}

void gfx_dotted(int x0, int x1, int y)
{
    RECORD(GI_FILL, x0, y, x1 - 1, y, 1, 0, "dotted");
    for (int x = x0; x < x1; x += 3) gfx_px(x, y, 1);
}

void gfx_dots(float cx, float cy, int n, float r)
{
    float gap = r * 3.2f, x0 = cx - (n - 1) * gap / 2;
    for (int i = 0; i < n; i++) gfx_disc(roundf(x0 + i * gap), roundf(cy), r, 1);
}

/* ---------- text ---------- */
static uint32_t utf8_next(const char **pp)
{
    const uint8_t *p = (const uint8_t *)*pp;
    uint32_t c = *p++;
    if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); p += 3; }
    else if (c >= 0xE0 && p[0] && p[1]) { c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63); p += 2; }
    else if (c >= 0xC0 && p[0]) { c = ((c & 31) << 6) | (p[0] & 63); p += 1; }
    *pp = (const char *)p;
    return c;
}

static int glyph_for(const stbtt_fontinfo *f, uint32_t cp)
{
    int g = stbtt_FindGlyphIndex(f, (int)cp);
    if (g) return g;
    if (cp == 0x2248) return stbtt_FindGlyphIndex(f, '~');
    if (cp == 0x2022) return stbtt_FindGlyphIndex(f, '*');
    if (cp == 0x2212) return stbtt_FindGlyphIndex(f, '-');
    return stbtt_FindGlyphIndex(f, '?');
}

float gfx_text_w(const char *s, float size, int font, float spacing)
{
    const stbtt_fontinfo *f = &s_font[font];
    float scale = stbtt_ScaleForMappingEmToPixels(f, size), x = 0;
    int prev = 0, n = 0;
    while (*s) {
        int g = glyph_for(f, utf8_next(&s)), adv, lsb;
        stbtt_GetGlyphHMetrics(f, g, &adv, &lsb);
        if (prev) x += stbtt_GetGlyphKernAdvance(f, prev, g) * scale;
        x += adv * scale + spacing;
        prev = g; n++;
    }
    if (n) x -= spacing;
    return x;
}

void gfx_text(const char *s, float x, float y, float size, int font, int align, float spacing, int c)
{
    const stbtt_fontinfo *f = &s_font[font];
    float scale = stbtt_ScaleForMappingEmToPixels(f, size);
    if (align != AL_LEFT) {
        float w = gfx_text_w(s, size, font, spacing);
        x -= align == AL_CENTER ? w / 2 : w;
    }
    x = roundf(x);
    int base = (int)lroundf(y), prev = 0, thr = INK_THRESHOLD(size);
#ifdef GFX_RECORD
    const char *text = s;
    int bx0 = 1 << 20, by0 = 1 << 20, bx1 = -(1 << 20), by1 = -(1 << 20);
#endif
    while (*s) {
        int g = glyph_for(f, utf8_next(&s)), adv, lsb;
        stbtt_GetGlyphHMetrics(f, g, &adv, &lsb);
        if (prev) x += stbtt_GetGlyphKernAdvance(f, prev, g) * scale;
        int ix = (int)floorf(x);
        float shift = x - ix;
        int x0, y0, x1, y1;
        stbtt_GetGlyphBitmapBoxSubpixel(f, g, scale, scale, shift, 0, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0 && gw <= GLYPH_MAX && gh <= GLYPH_MAX) {
            memset(s_glyph, 0, (size_t)gw * gh);
            stbtt_MakeGlyphBitmapSubpixel(f, s_glyph, gw, gh, gw, scale, scale, shift, 0, g);
            for (int row = 0; row < gh; row++)
                for (int col = 0; col < gw; col++)
                    if (s_glyph[row * gw + col] > thr) {
                        gfx_px(ix + x0 + col, base + y0 + row, c);
#ifdef GFX_RECORD
                        int px = ix + x0 + col, py = base + y0 + row;
                        if (px < bx0) bx0 = px;
                        if (px > bx1) bx1 = px;
                        if (py < by0) by0 = py;
                        if (py > by1) by1 = py;
#endif
                    }
        }
        x += adv * scale + spacing;
        prev = g;
    }
#ifdef GFX_RECORD
    if (bx1 >= bx0) record(GI_TEXT, bx0, by0, bx1, by1, c, size, text);
#endif
}

float gfx_fit(const char *s, float maxw, float size, int font)
{
    for (; size > 12; size -= 2)
        if (gfx_text_w(s, size, font, 0) <= maxw) break;
    return size;
}

void gfx_clip(char *s, float maxw, float size, int font, float spacing)
{
    size_t n = strlen(s);
    while (n > 1 && gfx_text_w(s, size, font, spacing) > maxw) {
        n--;
        while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) n--;   // do not cut a UTF-8 sequence in half
        s[n] = 0;
    }
}

/* ---------- pig ---------- */
static bool in_rr(float x, float y, float rx, float ry, float w, float h, float r)
{
    if (x < rx || x > rx + w || y < ry || y > ry + h) return false;
    float cx = x < rx + r ? rx + r : x > rx + w - r ? rx + w - r : x;
    float cy = y < ry + r ? ry + r : y > ry + h - r ? ry + h - r : y;
    float dx = x - cx, dy = y - cy;
    return dx * dx + dy * dy <= r * r;
}
static float edge(float px, float py, float ax, float ay, float bx, float by)
{
    return (px - bx) * (ay - by) - (ax - bx) * (py - by);
}
static bool in_tri(float px, float py, float ax, float ay, float bx, float by, float cx, float cy)
{
    float d1 = edge(px, py, ax, ay, bx, by), d2 = edge(px, py, bx, by, cx, cy), d3 = edge(px, py, cx, cy, ax, ay);
    bool neg = d1 < 0 || d2 < 0 || d3 < 0, pos = d1 > 0 || d2 > 0 || d3 > 0;
    return !(neg && pos);
}
static bool in_disc(float x, float y, float cx, float cy, float r)
{
    float dx = x - cx, dy = y - cy;
    return dx * dx + dy * dy <= r * r;
}
// The pig is designed on a 160 x 120 grid.
static bool pig_body(float x, float y)
{
    float ex = (x - 78) / 56, ey = (y - 62) / 40;
    if (ex * ex + ey * ey <= 1) return true;                       // body
    if (in_rr(x, y, 122, 48, 32, 26, 7)) return true;              // snout
    if (in_tri(x, y, 92, 30, 120, 10, 122, 40)) return true;       // ear
    if (in_rr(x, y, 44, 90, 17, 26, 5) || in_rr(x, y, 98, 90, 17, 26, 5)) return true;   // legs
    float dx = x - 17, dy = y - 52, d = sqrtf(dx * dx + dy * dy);  // tail
    if (fabsf(d - 8) <= 2.5f) {
        float a = atan2f(dy, dx);
        if (a < 0) a += 2 * (float)M_PI;
        if (a >= 0.1f * (float)M_PI && a <= 1.6f * (float)M_PI) return true;
    }
    return false;
}
static bool pig_feature(float x, float y)
{
    return in_disc(x, y, 118, 52, 3.4f) || in_rr(x, y, 62, 31, 30, 4.5f, 2) ||
           in_disc(x, y, 146, 57, 1.9f) || in_disc(x, y, 146, 65, 1.9f);
}

void gfx_pig(int x, int y, int w, int h, float pct)
{
    if (pct < 0) pct = 0;
    if (pct > 1) pct = 1;
    RECORD(GI_SHAPE, x, y, x + w - 1, y + h - 1, 1, 0, "pig");
    RECORD_OFF(true);
    uint8_t *S = heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!S) { RECORD_OFF(false); return; }
    uint8_t *F = S + (size_t)w * h;
    for (int py = 0; py < h; py++)
        for (int px = 0; px < w; px++) {
            float dx = (px + 0.5f) * 160.0f / w, dy = (py + 0.5f) * 120.0f / h;
            S[py * w + px] = pig_body(dx, dy);
            F[py * w + px] = pig_feature(dx, dy);
        }
    const int t = 3;   // outline thickness
    int level = (int)lroundf((104 - pct * (104 - 22)) * h / 120.0f);
    for (int py = 0; py < h; py++)
        for (int px = 0; px < w; px++) {
            if (!S[py * w + px]) continue;
            bool inside = true;
            for (int dy = -t; dy <= t && inside; dy++)
                for (int dx = -t; dx <= t; dx++) {
                    int xx = px + dx, yy = py + dy;
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h || !S[yy * w + xx]) { inside = false; break; }
                }
            bool filled = py >= level;
            bool on = !inside || filled;
            if (F[py * w + px] && inside) on = !filled;
            gfx_px(x + px, y + py, on);
        }
    free(S);
    // a coin dropping into the slot
    float cx = roundf(x + 77.0f * w / 160), cy = roundf(y + 10.0f * h / 120);
    gfx_ring(cx, cy, 7, 2, 1);
    gfx_fill((int)cx - 1, (int)cy - 3, 2, 7, 1);
    RECORD_OFF(false);
}

/* ---------- QR ---------- */
static struct { int x, y, size, dark; } s_qr;

static void qr_draw(esp_qrcode_handle_t q)
{
    int n = esp_qrcode_get_size(q);
    int s = s_qr.size / (n + 2);
    if (s < 1) s = 1;
    int o = (s_qr.size - n * s) / 2;
    for (int r = 0; r < n; r++)
        for (int c = 0; c < n; c++)
            if (esp_qrcode_get_module(q, c, r)) gfx_fill(s_qr.x + o + c * s, s_qr.y + o + r * s, s, s, s_qr.dark);
}

void gfx_qr(const char *text, int x, int y, int size, bool panel_inverted)
{
    int light = panel_inverted ? 1 : 0;
    RECORD(GI_SHAPE, x, y, x + size - 1, y + size - 1, 1, 0, "qr");
    RECORD_OFF(true);
    gfx_fill(x, y, size, size, light);
    s_qr.x = x; s_qr.y = y; s_qr.size = size; s_qr.dark = !light;
    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func = qr_draw;
    cfg.max_qrcode_version = 12;
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
    esp_qrcode_generate(&cfg, text);
    RECORD_OFF(false);
}
