/* Shared by ui.c and ui_draw.c. */
#ifndef OTC_UI_PRIVATE_H
#define OTC_UI_PRIVATE_H

#include "otc/ui.h"

typedef struct {
    const char *name;
    int setting; /* otc_ui_setting_t, or one of the pages below */
} otc_ui_item_t;

#define OTC_UI_PAGE_INFO (-1)
#define OTC_UI_PAGE_SETUP (-2) /* confirm pages: hold Back (OK) to go ahead */
#define OTC_UI_PAGE_RESET (-3)
#define OTC_UI_PAGE_PAIR (-4)  /* no page: chosen, it hands over to the pairing screens */

extern const otc_ui_item_t otc_ui_items[OTC_UI_ITEMS];

/* The hidden game (ui_game.c). */
void otc_ui_game_start(otc_ui_t *ui);
/* ok and back: those presses this tick (Back, Menu); turn: dial clicks not taken by the volume. */
void otc_ui_game_tick(otc_ui_t *ui, bool ok, bool back, int turn);
void otc_ui_game_draw(const otc_ui_t *ui, otc_fb_t *fb);

#endif
