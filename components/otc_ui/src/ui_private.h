/* Shared by ui.c and ui_draw.c. */
#ifndef OTC_UI_PRIVATE_H
#define OTC_UI_PRIVATE_H

#include "otc/ui.h"

typedef struct {
    const char *name;
    int setting; /* otc_ui_setting_t, or -1 for a page with nothing to set */
} otc_ui_item_t;

extern const otc_ui_item_t otc_ui_items[OTC_UI_ITEMS];

#endif
