/*
 * A 128x64 one-bit picture and the few drawing calls the OLED screens need.
 * Layout matches the display controller: 8 bands ("pages") of 8 rows; byte [page * 128 + x]
 * holds column x of that band, bit 0 at the top.
 */
#ifndef OTC_DRV_GFX_H
#define OTC_DRV_GFX_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_FB_WIDTH 128
#define OTC_FB_HEIGHT 64
#define OTC_FB_PAGES 8
#define OTC_FONT_W 6 /* 5 columns of glyph plus 1 of spacing */
#define OTC_FONT_H 8 /* 7 rows of glyph plus 1 of spacing */

typedef struct {
    uint8_t px[OTC_FB_WIDTH * OTC_FB_PAGES];
} otc_fb_t;

void otc_fb_clear(otc_fb_t *fb);
void otc_fb_pixel(otc_fb_t *fb, int x, int y, bool on);
bool otc_fb_get(const otc_fb_t *fb, int x, int y);

/* Filled and outlined rectangles. Anything outside the picture is clipped. */
void otc_fb_fill(otc_fb_t *fb, int x, int y, int w, int h, bool on);
void otc_fb_rect(otc_fb_t *fb, int x, int y, int w, int h, bool on);

/* Draw text with its top-left corner at (x, y). scale 1 is 6x8 pixels per character, scale 2
 * is 12x16. Characters outside printable ASCII are drawn as '?'. Returns the x just past the
 * text. */
int otc_fb_text(otc_fb_t *fb, int x, int y, const char *s, int scale, bool on);

/* The 5 column bytes of a character's glyph (bit 0 at the top). */
const uint8_t *otc_font_glyph(char c);

#ifdef __cplusplus
}
#endif

#endif /* OTC_DRV_GFX_H */
