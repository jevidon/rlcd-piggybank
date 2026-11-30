#pragma once
#include <stdbool.h>
#include <stdint.h>

// 1-bit drawing surface. Colour 1 = ink (dark), 0 = paper.
enum { FONT_BOLD, FONT_SEMI, FONT_MONO };
enum { AL_LEFT, AL_CENTER, AL_RIGHT };

void gfx_init(void);
void gfx_begin(int w, int h);          // clear to paper and set the size
int  gfx_w(void);
int  gfx_h(void);
const uint8_t *gfx_pixels(void);

void gfx_px(int x, int y, int c);
void gfx_fill(int x, int y, int w, int h, int c);
void gfx_frame(int x, int y, int w, int h, int c);
void gfx_disc(float cx, float cy, float r, int c);
void gfx_ring(float cx, float cy, float r, float thickness, int c);
void gfx_dotted(int x0, int x1, int y);
void gfx_dots(float cx, float cy, int n, float r);

// size is the font size in pixels (em height), y is the text baseline.
float gfx_text_w(const char *s, float size, int font, float spacing);
void  gfx_text(const char *s, float x, float y, float size, int font, int align, float spacing, int c);
// Largest size (stepping down by 2 from `size`) at which s fits in maxw.
float gfx_fit(const char *s, float maxw, float size, int font);
// Shortens s in place until it fits.
void  gfx_clip(char *s, float maxw, float size, int font, float spacing);

// Piggy bank outline that fills from the feet up. pct is 0..1.
void gfx_pig(int x, int y, int w, int h, float pct);
// QR code in a size x size square. Stays dark-on-light when the panel is inverted.
void gfx_qr(const char *text, int x, int y, int size, bool panel_inverted);

#ifdef GFX_RECORD
// Host builds only (tests/host/render_faces.c): every text and shape drawn since gfx_begin, for the layout
// checks. Text boxes are the ink actually set, before clipping to the screen. Not in the firmware.
enum { GI_TEXT, GI_FILL, GI_SHAPE };
typedef struct { int kind, x0, y0, x1, y1, c; float size; char s[100]; } gfx_item_t;
#define GFX_ITEMS_MAX 1024
extern gfx_item_t gfx_items[GFX_ITEMS_MAX];
extern int gfx_nitems;
#endif
