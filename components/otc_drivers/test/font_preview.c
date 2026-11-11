/* Prints the whole font and a sample screen as text, to check the glyphs by eye:
 *   build/host/components/otc_drivers/font_preview */
#include <stdio.h>

#include "otc/drv/gfx.h"

static void print(const otc_fb_t *fb, int rows)
{
    for (int y = 0; y < rows; y++) {
        for (int x = 0; x < OTC_FB_WIDTH; x++) {
            putchar(otc_fb_get(fb, x, y) ? '#' : '.');
        }
        putchar('\n');
    }
}

int main(void)
{
    otc_fb_t fb;
    otc_fb_clear(&fb);
    char line[22];
    for (int row = 0; row < 5; row++) {
        for (int i = 0; i < 21; i++) {
            int c = 0x20 + row * 21 + i;
            line[i] = (char)(c <= 0x7E ? c : ' ');
        }
        line[21] = '\0';
        otc_fb_text(&fb, 0, row * 8, line, 1, true);
    }
    print(&fb, 40);
    return 0;
}
