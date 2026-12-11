/*
 * The hidden game, "Stage Run": a stagehand in a headset runs across the stage, jumping the road
 * cases left in the way. Back (OK) jumps, held for a higher jump; Menu leaves. Opened by holding Fn
 * and Back together on the Info page (ui.c). It runs in the UI tick with no memory of its own
 * beyond otc_ui_game_t; the talk keys keep working throughout, and a call ends it.
 */
#include <stdio.h>
#include <string.h>

#include "ui_private.h"

#define W OTC_FB_WIDTH
#define SUB 16             /* positions in 1/16 pixel */
#define FLOOR_Y 58         /* the row the runner's feet stand on */
#define RUNNER_X 14
#define RUNNER_W 7
#define RUNNER_H 11
#define JUMP_V 52          /* upward speed at take-off, 1/16 px a tick */
#define JUMP_CUT 16        /* Back let go early: the rise slows to this, for a short hop */
#define GRAVITY 4
#define SPEED_START 28     /* 1.75 px a tick, 88 px a second */
#define SPEED_MAX 64
#define OFF_STAGE (-1000 * SUB) /* a case slot with no case in it */
#define AGAIN_MS 600       /* after a crash, this long before Back starts again */

static uint32_t rand_next(otc_ui_game_t *g)
{
    g->rng = g->rng * 1664525u + 1013904223u;
    return g->rng >> 16;
}

static int32_t rand_range(otc_ui_game_t *g, int32_t lo, int32_t hi)
{
    return lo + (int32_t)(rand_next(g) % (uint32_t)(hi - lo + 1));
}

static void new_run(otc_ui_game_t *g)
{
    g->y = 0;
    g->vy = 0;
    g->speed = SPEED_START;
    g->distance = 0;
    g->score = 0;
    for (int i = 0; i < OTC_UI_GAME_CASES; i++) {
        g->case_x[i] = OFF_STAGE;
    }
    g->next_gap = 40 * SUB; /* a moment before the first case */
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

static bool crashed(const otc_ui_game_t *g)
{
    int32_t feet = g->y / SUB; /* pixels above the floor */
    for (int i = 0; i < OTC_UI_GAME_CASES; i++) {
        if (g->case_x[i] == OFF_STAGE) {
            continue;
        }
        int32_t x = g->case_x[i] / SUB;
        /* A pixel of mercy on each side. */
        if (RUNNER_X + RUNNER_W - 1 > x + 1 && RUNNER_X + 1 < x + g->case_w[i] - 1 && feet < g->case_h[i] - 1) {
            return true;
        }
    }
    return false;
}

static void step(otc_ui_game_t *g, bool jump_held, bool jump_pressed)
{
    /* The runner. */
    if (g->y == 0 && jump_pressed) {
        g->vy = JUMP_V;
    }
    if (!jump_held && g->vy > JUMP_CUT) {
        g->vy = JUMP_CUT;
    }
    if (g->y > 0 || g->vy > 0) {
        g->y += g->vy;
        g->vy -= GRAVITY;
        if (g->y <= 0) {
            g->y = 0;
            g->vy = 0;
        }
    }
    /* The stage. */
    g->distance += (uint32_t)g->speed;
    g->score = g->distance / (SUB * 8);
    int32_t speed = SPEED_START + (int32_t)(g->score / 40);
    g->speed = speed > SPEED_MAX ? SPEED_MAX : speed;
    for (int i = 0; i < OTC_UI_GAME_CASES; i++) {
        if (g->case_x[i] == OFF_STAGE) {
            continue;
        }
        g->case_x[i] -= g->speed;
        if (g->case_x[i] < -(int32_t)g->case_w[i] * SUB) {
            g->case_x[i] = OFF_STAGE; /* gone off the left */
        }
    }
    g->next_gap -= g->speed;
    if (g->next_gap <= 0) {
        for (int i = 0; i < OTC_UI_GAME_CASES; i++) {
            if (g->case_x[i] == OFF_STAGE) {
                g->case_x[i] = W * SUB;
                g->case_w[i] = (uint8_t)rand_range(g, 6, 12);
                g->case_h[i] = (uint8_t)rand_range(g, 7, 13);
                break;
            }
        }
        /* Room to land and take off again, more at speed. */
        g->next_gap = (rand_range(g, 42, 96) + g->speed / 2) * SUB;
    }
}

void otc_ui_game_tick(otc_ui_t *ui, const otc_ui_input_t *in, const otc_ui_input_t *was)
{
    otc_ui_game_t *g = &ui->game;
    bool ok = in->back, ok_edge = in->back && !was->back;
    if (in->menu && !was->menu) {
        ui->screen = OTC_UI_EDIT; /* back to the Info page */
        return;
    }
    switch (g->state) {
    case OTC_UI_GAME_READY:
        if (ok_edge) {
            g->state = OTC_UI_GAME_RUN;
            step(g, true, true);
        }
        break;
    case OTC_UI_GAME_RUN:
        step(g, ok, ok_edge);
        if (crashed(g)) {
            g->state = OTC_UI_GAME_OVER;
            g->over_ms = ui->now_ms;
            if (g->score > g->best) {
                g->best = g->score;
            }
        }
        break;
    case OTC_UI_GAME_OVER:
        if (ok_edge && ui->now_ms - g->over_ms >= AGAIN_MS) {
            new_run(g);
            g->state = OTC_UI_GAME_RUN;
            step(g, true, true);
        }
        break;
    }
}

/* The stagehand, headset on: body, then two strides (one also used in the air). */
static const char *const BODY[9] = {"..###..", ".#####.", "#######", ".#####.", "..###..",
                                    "...#...", ".#####.", "#.###.#", "..###.."};
static const char *const LEGS[2][2] = {{"..#.#..", ".#...#."}, {"..#.#..", "..#.#.."}};

static void runner(otc_fb_t *fb, int feet_y, int stride)
{
    int top = feet_y - RUNNER_H + 1;
    for (int r = 0; r < RUNNER_H; r++) {
        const char *row = r < 9 ? BODY[r] : LEGS[stride][r - 9];
        for (int c = 0; c < RUNNER_W; c++) {
            if (row[c] == '#') {
                otc_fb_pixel(fb, RUNNER_X + c, top + r, true);
            }
        }
    }
}

static void road_case(otc_fb_t *fb, int x, int w, int h)
{
    int top = FLOOR_Y + 1 - h;
    otc_fb_rect(fb, x, top, w, h, true);
    otc_fb_fill(fb, x, top, w, 2, true);                /* the lid */
    otc_fb_fill(fb, x + 1, top + h / 2 + 1, w - 2, 1, true); /* the band round its middle */
}

static void centered(otc_fb_t *fb, int y, const char *s, int scale)
{
    int w = (int)strlen(s) * OTC_FONT_W * scale - scale;
    otc_fb_text(fb, (W - w) / 2, y, s, scale, true);
}

void otc_ui_game_draw(const otc_ui_t *ui, otc_fb_t *fb)
{
    const otc_ui_game_t *g = &ui->game;
    char buf[16];
    snprintf(buf, sizeof buf, "HI %lu", (unsigned long)g->best);
    otc_fb_text(fb, 0, 0, buf, 1, true);
    snprintf(buf, sizeof buf, "%lu", (unsigned long)g->score);
    otc_fb_text(fb, W - (int)strlen(buf) * OTC_FONT_W, 0, buf, 1, true);

    /* The stage floor, its boards scrolling past. */
    otc_fb_fill(fb, 0, FLOOR_Y + 1, W, 1, true);
    int shift = (int)((g->distance / SUB) % 8u);
    for (int x = -shift; x < W; x += 8) {
        otc_fb_fill(fb, x < 0 ? 0 : x, FLOOR_Y + 4, x < 0 ? 3 + x : 3, 1, true);
    }
    for (int i = 0; i < OTC_UI_GAME_CASES; i++) {
        if (g->case_x[i] != OFF_STAGE) {
            road_case(fb, (int)(g->case_x[i] / SUB), g->case_w[i], g->case_h[i]);
        }
    }
    int stride = g->y > 0 ? 0 : (int)((g->distance / (SUB * 6)) % 2u);
    runner(fb, FLOOR_Y - (int)(g->y / SUB), stride);

    if (g->state == OTC_UI_GAME_READY) {
        centered(fb, 14, "STAGE RUN", 2);
        centered(fb, 34, "Back: jump", 1);
        centered(fb, 43, "Menu: leave", 1);
    } else if (g->state == OTC_UI_GAME_OVER) {
        centered(fb, 14, "CURTAIN!", 2);
        centered(fb, 34, "Back: again", 1);
    }
}
