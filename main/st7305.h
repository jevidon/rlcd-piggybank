#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// ST7305 reflective LCD, used as 400 x 300 (landscape), 1 bit per pixel.
void st7305_init(void);
// Sends a picture to the panel. px holds w*h bytes, 1 = ink (dark), 0 = paper.
// (w,h) must be 400x300. flip turns it upside down. invert swaps ink and paper.
void st7305_show(const uint8_t *px, int w, int h, bool flip, bool invert);
// After a wake from deep sleep that st7305_sleep() prepared: takes the held lines back without resetting the
// panel (no blank flash) and returns it to high power mode for drawing. Instead of st7305_init().
void st7305_resume(void);
// Before deep sleep: low power mode (the picture stays), control lines held. Nothing may draw after this.
void st7305_sleep(void);
// Builds a 1-bit BMP of what is on the panel now. Caller frees *out. Returns the size, 0 on failure.
size_t st7305_bmp(uint8_t **out);
