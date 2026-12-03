/*
 * Setup mode's screen: how to join the pack's Wi-Fi hotspot, as text and as a QR code a phone
 * camera can scan, and what setup is doing. Portable, drawn and tested like the rest of the UI.
 */
#ifndef OTC_UI_SETUP_H
#define OTC_UI_SETUP_H

#include <stdint.h>

#include "otc/drv/gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_UI_QR_MAX 29 /* version 3: a Wi-Fi code for a short name and password fits */

typedef struct {
    const char *ssid;     /* at most 10 characters show */
    const char *password;
    const char *address;  /* the set-up page, e.g. "10.0.0.1" */
    const char *line;     /* what is happening: "Waiting", "1 connected", "Updating 45%" */
    uint8_t qr_size;      /* modules a side, 0 for none */
    uint8_t qr[OTC_UI_QR_MAX][(OTC_UI_QR_MAX + 7) / 8]; /* bit set = dark module, row by row */
} otc_ui_setup_t;

void otc_ui_setup_qr_set(otc_ui_setup_t *s, int x, int y, bool dark);

void otc_ui_draw_setup(const otc_ui_setup_t *s, otc_fb_t *fb);

#ifdef __cplusplus
}
#endif

#endif /* OTC_UI_SETUP_H */
