/*
 * The hidden game, "Cable Run": steer a cable round the stage, collecting rolls of gaffer tape.
 * Each roll makes the cable longer and a little faster; running into the edge of the stage or the
 * cable itself tangles it. A grid game, one step at a time, so the screen's 10 frames a second is
 * plenty. Either dial steers (clockwise turns right, anticlockwise left), Enter starts, Menu leaves.
 * Opened by holding Fn and Enter together on the Info page (ui.c). It runs in the UI tick with its
 * state in otc_ui_game_t and no memory of its own; the talk keys, Reply and the volume keep
 * working throughout, and a call ends it.
 */
#include <stdio.h>
#include <string.h>

#include "ui_private.h"

#define W OTC_FB_WIDTH
#define COLS OTC_UI_GAME_COLS
#define ROWS OTC_UI_GAME_ROWS
#define CELL 4                /* pixels a side */
#define FIELD_X 2             /* the top-left cell's corner */
#define FIELD_Y 11
#define START_LENGTH 4
#define STEP_START_MS 220     /* time per step at the start ... */
#define STEP_LESS_MS 6        /* ... less this for every roll collected ... */
#define STEP_MIN_MS 90        /* ... down to this */
#define AGAIN_MS 600          /* after a tangle, this long before Enter starts again */

static uint32_t rand_next(otc_ui_game_t *g)
{
    g->rng = g->rng * 1664525u + 1013904223u;
    return g->rng >> 16;
}

static uint16_t body_at(const otc_ui_game_t *g, int i) /* 0 = head, length - 1 = tail */
{
    return g->body[(g->head + OTC_UI_GAME_CELLS - i) % OTC_UI_GAME_CELLS];
}

static bool on_body(const otc_ui_game_t *g, uint16_t cell, int skip_tail)
{
    for (int i = 0; i < g->length - skip_tail; i++) {
        if (body_at(g, i) == cell) {
            return true;
        }
    }
    return false;
}

/* A new roll on a free cell: a few random tries, then the first free one. */
static void place_food(otc_ui_game_t *g)
{
    for (int t = 0; t < 32; t++) {
        uint16_t c = (uint16_t)(rand_next(g) % OTC_UI_GAME_CELLS);
        if (!on_body(g, c, 0)) {
            g->food = c;
            return;
        }
    }
    for (uint16_t c = 0; c < OTC_UI_GAME_CELLS; c++) {
        if (!on_body(g, c, 0)) {
            g->food = c;
            return;
        }
    }
}

static uint32_t step_ms(const otc_ui_game_t *g)
{
    uint32_t less = g->score * STEP_LESS_MS;
    return less >= STEP_START_MS - STEP_MIN_MS ? STEP_MIN_MS : STEP_START_MS - less;
}

static void new_run(otc_ui_game_t *g)
{
    g->head = START_LENGTH - 1;
    g->length = START_LENGTH;
    for (int i = 0; i < START_LENGTH; i++) { /* along the middle row, heading right */
        g->body[i] = (uint16_t)((ROWS / 2) * COLS + 3 + i);
    }
    g->dir = 0;
    g->turns[0] = g->turns[1] = 0;
    g->score = 0;
    place_food(g);
}

void otc_ui_game_start(otc_ui_t *ui)
{
    otc_ui_game_t *g = &ui->game;
    uint32_t best = g->best;
    memset(g, 0, sizeof *g);
    g->best = best;
    g->rng = ui->now_ms | 1u;
    g->state = OTC_UI_GAME_READY;
    new_run(g);
}

static void tangled(otc_ui_t *ui)
{
    otc_ui_game_t *g = &ui->game;
    g->state = OTC_UI_GAME_OVER;
    g->over_ms = ui->now_ms;
    if (g->score > g->best) {
        g->best = g->score;
    }
}

static void step(otc_ui_t *ui)
{
    otc_ui_game_t *g = &ui->game;
    if (g->turns[0] != 0) {
        g->dir = (uint8_t)((g->dir + 4 + g->turns[0]) % 4);
        g->turns[0] = g->turns[1];
        g->turns[1] = 0;
    }
    uint16_t at = body_at(g, 0);
    int col = at % COLS, row = at / COLS;
    static const int8_t dc[4] = {1, 0, -1, 0}, dr[4] = {0, 1, 0, -1};
    col += dc[g->dir];
    row += dr[g->dir];
    if (col < 0 || col >= COLS || row < 0 || row >= ROWS) {
        tangled(ui); /* off the edge of the stage */
        return;
    }
    uint16_t next = (uint16_t)(row * COLS + col);
    bool eat = next == g->food;
    if (on_body(g, next, eat ? 0 : 1)) { /* the tail moves on unless the cable grows */
        tangled(ui);
        return;
    }
    g->head = (uint16_t)((g->head + 1) % OTC_UI_GAME_CELLS);
    g->body[g->head] = next;
    if (eat) {
        g->length++;
        g->score++;
        if (g->length >= OTC_UI_GAME_CELLS) {
            tangled(ui); /* the whole stage is cable: nowhere left to go */
            return;
        }
        place_food(g);
    }
}

void otc_ui_game_tick(otc_ui_t *ui, bool ok, bool back, int turn)
{
    otc_ui_game_t *g = &ui->game;
    const uint32_t now = ui->now_ms;
    if (back) {
        ui->screen = OTC_UI_EDIT; /* back to the Info page */
        return;
    }
    switch (g->state) {
    case OTC_UI_GAME_READY:
        if (ok) {
            g->state = OTC_UI_GAME_RUN;
            g->next_step_ms = now + step_ms(g);
        }
        break;
    case OTC_UI_GAME_RUN:
        /* Each click is a turn; two can wait, so a quick double click turns the cable round. */
        for (int n = turn < 0 ? -turn : turn; n > 0; n--) {
            int8_t t = turn > 0 ? 1 : -1;
            if (g->turns[0] == 0) {
                g->turns[0] = t;
            } else if (g->turns[1] == 0) {
                g->turns[1] = t;
            }
        }
        if ((int32_t)(now - g->next_step_ms) >= 0) {
            g->next_step_ms = now + step_ms(g);
            step(ui);
        }
        break;
    case OTC_UI_GAME_OVER:
        if (ok && now - g->over_ms >= AGAIN_MS) {
            new_run(g);
            g->state = OTC_UI_GAME_RUN;
            g->next_step_ms = now + step_ms(g);
        }
        break;
    }
}

static void cell_xy(uint16_t cell, int *x, int *y)
{
    *x = FIELD_X + (cell % COLS) * CELL;
    *y = FIELD_Y + (cell / COLS) * CELL;
}

static void centered(otc_fb_t *fb, int y, const char *s, int scale)
{
    int w = (int)strlen(s) * OTC_FONT_W * scale - scale;
    int x = (W - w) / 2;
    otc_fb_fill(fb, x - 2, y - 2, w + 4, OTC_FONT_H * scale + 2, false); /* a clear box behind the words */
    otc_fb_text(fb, x, y, s, scale, true);
}

void otc_ui_game_draw(const otc_ui_t *ui, otc_fb_t *fb)
{
    const otc_ui_game_t *g = &ui->game;
    char buf[16];
    snprintf(buf, sizeof buf, "TAPE %lu", (unsigned long)g->score);
    otc_fb_text(fb, 0, 0, buf, 1, true);
    snprintf(buf, sizeof buf, "HI %lu", (unsigned long)g->best);
    otc_fb_text(fb, W - (int)strlen(buf) * OTC_FONT_W + 1, 0, buf, 1, true);
    otc_fb_rect(fb, 0, FIELD_Y - 1, W, ROWS * CELL + 2, true); /* the edge of the stage */

    /* The tape roll: a ring. */
    int x, y;
    cell_xy(g->food, &x, &y);
    otc_fb_rect(fb, x, y, 3, 3, true);

    /* The cable: a 3x3 block a cell, joined to the next, the head a little bigger. */
    for (int i = 0; i < g->length; i++) {
        uint16_t c = body_at(g, i);
        cell_xy(c, &x, &y);
        otc_fb_fill(fb, x, y, 3, 3, true);
        if (i + 1 < g->length) {
            int nx, ny;
            cell_xy(body_at(g, i + 1), &nx, &ny);
            otc_fb_fill(fb, (x < nx ? x : nx) + (x != nx ? 3 : 0), (y < ny ? y : ny) + (y != ny ? 3 : 0),
                        x != nx ? 1 : 3, y != ny ? 1 : 3, true);
        }
    }
    cell_xy(body_at(g, 0), &x, &y);
    otc_fb_rect(fb, x - 1, y - 1, 5, 5, true);

    if (g->state == OTC_UI_GAME_READY) {
        centered(fb, 16, "CABLE RUN", 2);
        centered(fb, 38, "Dials steer", 1);
        centered(fb, 49, "Enter: go", 1);
    } else if (g->state == OTC_UI_GAME_OVER) {
        centered(fb, 18, "TANGLED!", 2);
        centered(fb, 42, "Enter: again", 1);
    }
}
