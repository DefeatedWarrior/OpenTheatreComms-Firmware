#include "otc/ui_setup.h"

#include <stdbool.h>
#include <string.h>

void otc_ui_setup_qr_set(otc_ui_setup_t *s, int x, int y, bool dark)
{
    if (x < 0 || y < 0 || x >= OTC_UI_QR_MAX || y >= OTC_UI_QR_MAX) {
        return;
    }
    uint8_t bit = (uint8_t)(1u << (x & 7));
    if (dark) {
        s->qr[y][x / 8] |= bit;
    } else {
        s->qr[y][x / 8] &= (uint8_t)~bit;
    }
}

static bool qr_dark(const otc_ui_setup_t *s, int x, int y)
{
    return (s->qr[y][x / 8] >> (x & 7)) & 1u;
}

static void text_fit(otc_fb_t *fb, int x, int y, const char *t)
{
    char buf[11];
    size_t n = strlen(t);
    if (n > sizeof buf - 1) {
        n = sizeof buf - 1;
    }
    memcpy(buf, t, n);
    buf[n] = '\0';
    otc_fb_text(fb, x, y, buf, 1, true);
}

void otc_ui_draw_setup(const otc_ui_setup_t *s, otc_fb_t *fb)
{
    otc_fb_clear(fb);
    /* The code on the left, dark modules on a lit square: scanners expect dark on light, and
     * the lit border is the quiet zone they need. */
    int n = s->qr_size <= OTC_UI_QR_MAX ? s->qr_size : 0;
    int text_x = 2;
    if (n > 0) {
        int scale = OTC_FB_HEIGHT / (n + 4) > 0 ? OTC_FB_HEIGHT / (n + 4) : 1;
        if (scale < 2 && OTC_FB_HEIGHT / (n + 2) >= 2) {
            scale = 2; /* a narrower quiet zone beats modules one pixel wide */
        }
        int side = OTC_FB_HEIGHT;
        int off = (side - n * scale) / 2;
        otc_fb_fill(fb, 0, 0, side, side, true);
        for (int y = 0; y < n; y++) {
            for (int x = 0; x < n; x++) {
                if (qr_dark(s, x, y)) {
                    otc_fb_fill(fb, off + x * scale, off + y * scale, scale, scale, false);
                }
            }
        }
        text_x = side + 3;
    }
    text_fit(fb, text_x, 0, "Wi-Fi");
    text_fit(fb, text_x, 9, s->ssid ? s->ssid : "");
    text_fit(fb, text_x, 19, "Password");
    text_fit(fb, text_x, 28, s->password ? s->password : "");
    text_fit(fb, text_x, 38, s->address ? s->address : "");
    otc_fb_fill(fb, text_x - 1, 47, OTC_FB_WIDTH - text_x + 1, 1, true);
    text_fit(fb, text_x, 49, s->line ? s->line : "");
}
