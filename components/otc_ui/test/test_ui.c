/* The beltpack UI (ui.h). Set OTC_UI_DUMP=1 to print each screen as text. */
#include <stdlib.h>
#include <string.h>

#include "otc/ui.h"
#include "otc/ui_pair.h"
#include "otc/ui_setup.h"
#include "otc_test.h"

static otc_ui_t ui;
static otc_ui_input_t in;
static otc_ui_status_t st;
static otc_ui_out_t out;
static uint32_t now;
static uint32_t changed; /* every change since the last reset */
static otc_ui_action_t action; /* the last action asked for */

static void setup(void)
{
    otc_ui_settings_t s = {
        /* volume, levels 1-4, sidetone, headset, boost, bright, dim, modes 1-4 */
        .value = {-10, 10, 10, 10, 10, 4, 0, 8, 6, 3, 2, 2, 2, 2},
        .min = {-57, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0},
        .max = {6, 15, 15, 15, 15, 8, 2, 24, 8, 12, 3, 3, 3, 3},
    };
    now = 1000;
    otc_ui_init(&ui, &s, "v0.4.2", now);
    memset(&in, 0, sizeof in);
    memset(&st, 0, sizeof st);
    st.link = OTC_UI_LINK_CONNECTED;
    st.pack_id = 3;
    st.signal = 3;
    st.battery_pct = 80;
    st.hours_left = -1;
    changed = 0;
}

static void run(uint32_t ms);

/* setup(), then past the start-up screen. */
static void start(void)
{
    setup();
    run(OTC_UI_SPLASH_MS);
    changed = 0;
}

/* Run for `ms` with the inputs as they are; dial turns count once. */
static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += OTC_UI_TICK_MS) {
        now += OTC_UI_TICK_MS;
        otc_ui_tick(&ui, &in, &st, now, &out);
        changed |= out.changed;
        if (out.action != OTC_UI_ACTION_NONE) {
            action = out.action;
        }
        in.dial[0] = in.dial[1] = 0;
    }
}

static void turn(int dial, int clicks)
{
    in.dial[dial] = (int8_t)clicks;
    run(OTC_UI_TICK_MS);
}

static void tap(bool *button)
{
    *button = true;
    run(100);
    *button = false;
    run(OTC_UI_TICK_MS);
}

static void dump(const char *title)
{
    if (!getenv("OTC_UI_DUMP")) {
        return;
    }
    otc_fb_t fb;
    otc_ui_draw(&ui, &fb);
    printf("-- %s\n", title);
    for (int y = 0; y < OTC_FB_HEIGHT; y++) {
        for (int x = 0; x < OTC_FB_WIDTH; x++) {
            putchar(otc_fb_get(&fb, x, y) ? '#' : '.');
        }
        putchar('\n');
    }
}

static int lit(const otc_fb_t *fb, int x0, int y0, int w, int h)
{
    int n = 0;
    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            n += otc_fb_get(fb, x, y);
        }
    }
    return n;
}

/* Each dial sets its pair's last-used key, starting with key 1 and key 3. */
static void test_dials_follow_last_key(void)
{
    start();
    turn(0, 2);
    CHECK_EQ(ui.set.value[OTC_UI_SET_LEVEL1], 12);
    CHECK(changed & (1u << OTC_UI_SET_LEVEL1));
    turn(1, -3);
    CHECK_EQ(ui.set.value[OTC_UI_SET_LEVEL3], 7);
    CHECK_EQ(ui.level_key, 2);
    dump("right dial turned down: key 3 at 7");

    tap(&in.key[1]); /* key 2: the left dial now sets it */
    tap(&in.key[1]); /* (and unlatch it again, after the double-tap window) */
    run(1000);
    turn(0, 1);
    CHECK_EQ(ui.set.value[OTC_UI_SET_LEVEL2], 11);
    CHECK_EQ(ui.set.value[OTC_UI_SET_LEVEL1], 12);
    tap(&in.key[3]);
    turn(1, 100);
    CHECK_EQ(ui.set.value[OTC_UI_SET_LEVEL4], OTC_UI_LEVEL_MAX); /* clamped */
    turn(1, 1);
    CHECK_EQ(out.changed, 0); /* already at the top: no change to report */

    /* The level stays big on screen for a moment, then goes. */
    CHECK_EQ(ui.level_key, 3);
    run(OTC_UI_OVERLAY_MS + 40);
    CHECK_EQ(ui.level_key, -1);
}

/* Fn held and turned: the volume. Menu opens the menu and closes it. */
static void test_menu_button(void)
{
    start();
    in.func = true;
    run(200);
    turn(0, 3);
    turn(1, -1);
    run(1000);
    in.func = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.set.value[OTC_UI_SET_VOLUME], -8);
    CHECK(changed == (1u << OTC_UI_SET_VOLUME)); /* the key levels did not move */
    CHECK_EQ(ui.screen, OTC_UI_HOME);
    dump("volume while Fn held");

    /* Fn alone opens nothing; Menu opens the menu and closes it again. */
    tap(&in.func);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
    tap(&in.menu);
    CHECK_EQ(ui.screen, OTC_UI_MENU);
    in.func = true; /* the volume from inside the menu too, without moving the menu */
    turn(0, 1);
    in.func = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.menu_pos, 0);
    CHECK_EQ(ui.set.value[OTC_UI_SET_VOLUME], -7);
    tap(&in.menu);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
}

/* Through the menu: move, pick, set, confirm, back out; and it closes by itself. */
static void test_menu(void)
{
    start();
    tap(&in.menu);
    dump("menu");
    turn(0, 1); /* Sidetone */
    CHECK_EQ(ui.menu_pos, 1);
    turn(1, 20);
    CHECK_EQ(ui.menu_pos, OTC_UI_ITEMS - 1); /* stops at the end */
    turn(1, -(OTC_UI_ITEMS - 2));           /* back to Sidetone */
    changed = 0;
    tap(&in.enter);
    CHECK_EQ(ui.screen, OTC_UI_EDIT);
    turn(0, -2);
    CHECK_EQ(ui.set.value[OTC_UI_SET_SIDETONE], 2);
    CHECK(changed == (1u << OTC_UI_SET_SIDETONE));
    dump("editing sidetone");
    tap(&in.enter);
    CHECK_EQ(ui.screen, OTC_UI_MENU);
    tap(&in.menu);
    CHECK_EQ(ui.screen, OTC_UI_HOME);

    /* The Info page sets nothing. */
    tap(&in.menu);
    turn(0, OTC_UI_ITEMS);
    turn(0, -3);
    tap(&in.enter);
    changed = 0;
    turn(0, 3);
    CHECK_EQ(changed, 0);
    dump("info");

    /* Left alone, it closes. */
    run(OTC_UI_MENU_IDLE_MS - 200);
    CHECK_EQ(ui.screen, OTC_UI_EDIT);
    run(400);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
}

/* The talk keys work with the menu open, and the menu does not take them. */
static void test_talk_in_menu(void)
{
    start();
    tap(&in.menu);
    in.key[2] = true;
    run(1000); /* a hold: momentary */
    CHECK_EQ(out.talk_mask, 1u << 2);
    CHECK_EQ(ui.screen, OTC_UI_MENU);
    in.key[2] = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(out.talk_mask, 0);

    /* A tap latches, at home too: a big banner, then key 1's tile filled in. */
    tap(&in.menu);
    tap(&in.key[0]);
    run(500);
    CHECK_EQ(out.talk_mask, 1u << 0);
    CHECK(out.led[OTC_UI_LED_KEY1].r > 0 && out.led[OTC_UI_LED_KEY1].g == 0);
    otc_fb_t fb;
    otc_ui_draw(&ui, &fb);
    CHECK(lit(&fb, 0, 18, OTC_FB_WIDTH, 26) > 1800); /* the banner */
    dump("talk on key 1: banner");
    run(OTC_UI_POPUP_MS);
    otc_ui_draw(&ui, &fb);
    CHECK(lit(&fb, 2, 11, 60, 19) > 700);  /* key 1's tile filled */
    CHECK(lit(&fb, 66, 11, 60, 19) < 500); /* key 3's not (filled is about 1100) */
    dump("key 1 latched");
}

/* A call coming in: buzz three times, flash the keys, show who; Fn held replies. */
static void test_call(void)
{
    start();
    st.called = true;
    st.caller_id = 7;
    st.call_keys = 1u << 1;
    int buzz_ticks = 0, edges = 0;
    bool was = false;
    for (int i = 0; i < 50; i++) {
        run(OTC_UI_TICK_MS);
        buzz_ticks += out.motor;
        edges += out.motor && !was;
        was = out.motor;
    }
    CHECK_EQ(edges, 3);
    CHECK_EQ(buzz_ticks, 3 * OTC_UI_BUZZ_ON_MS / OTC_UI_TICK_MS + 1);
    CHECK_EQ(ui.last_caller, 7);

    /* Key 2 flashes amber; the others stay dim. */
    int amber = 0, dark = 0;
    for (int i = 0; i < 50; i++) {
        run(OTC_UI_TICK_MS);
        amber += out.led[OTC_UI_LED_KEY2].r > 100 && out.led[OTC_UI_LED_KEY2].g > 20;
        dark += out.led[OTC_UI_LED_KEY2].r == 0;
        CHECK(out.led[OTC_UI_LED_KEY1].r < 20);
    }
    CHECK(amber > 15 && dark > 15);
    dump("call from pack 7");

    st.called = false;
    st.call_keys = 0;
    in.func = true;
    run(OTC_UI_REPLY_MS - 100);
    CHECK(!out.reply); /* not yet: it might be a Shift combo */
    run(200);
    CHECK(out.reply);
    turn(0, 2); /* the volume while replying keeps the reply going */
    CHECK(out.reply);
    dump("reply held");
    in.func = false;
    run(OTC_UI_TICK_MS);
    CHECK(!out.reply);

    /* Shown for a while after, then gone; Enter at home forgets the caller. */
    CHECK(ui.call_shown);
    run(OTC_UI_CALL_SHOWN_MS);
    CHECK(!ui.call_shown);
    tap(&in.enter);
    CHECK_EQ(ui.last_caller, 0);
    in.func = true;
    run(OTC_UI_REPLY_MS + 100);
    CHECK(!out.reply);
    in.func = false;
}

/* The status lights and the brightness setting. */
static void test_lights(void)
{
    start();
    run(OTC_UI_TICK_MS);
    CHECK(out.led[OTC_UI_LED_LINK].g > 0 && out.led[OTC_UI_LED_LINK].r == 0);
    CHECK_EQ(out.led[OTC_UI_LED_BATTERY].r + out.led[OTC_UI_LED_BATTERY].g, 0);
    st.link = OTC_UI_LINK_NO_RADIO;
    st.battery_pct = 9;
    int red_batt = 0;
    for (int i = 0; i < 50; i++) {
        run(OTC_UI_TICK_MS);
        CHECK(out.led[OTC_UI_LED_LINK].r > 0);
        red_batt += out.led[OTC_UI_LED_BATTERY].r > 0;
    }
    CHECK(red_batt > 15 && red_batt < 35); /* flashing */
    dump("no radio, low battery");
    st.charging = true;
    run(OTC_UI_TICK_MS);
    CHECK(out.led[OTC_UI_LED_BATTERY].r > 0 && out.led[OTC_UI_LED_BATTERY].g > 0);

    /* Brightness scales every light. */
    st.link = OTC_UI_LINK_CONNECTED;
    run(OTC_UI_TICK_MS);
    int full = out.led[OTC_UI_LED_BATTERY].r;
    otc_ui_set_value(&ui, OTC_UI_SET_BRIGHT, 1);
    run(OTC_UI_TICK_MS);
    CHECK(out.led[OTC_UI_LED_BATTERY].r * 4 < full);
    otc_ui_set_value(&ui, OTC_UI_SET_BRIGHT, 99);
    CHECK_EQ(ui.set.value[OTC_UI_SET_BRIGHT], 8);

    /* A key with no channel stays dark and shows no level. */
    otc_ui_set_value(&ui, OTC_UI_SET_MODE4, OTC_KEY_OFF);
    otc_ui_set_key_label(&ui, 3, "");
    otc_ui_set_key_label(&ui, 0, "DSM");
    run(OTC_UI_TICK_MS);
    CHECK_EQ(out.led[OTC_UI_LED_KEY4].r + out.led[OTC_UI_LED_KEY4].g + out.led[OTC_UI_LED_KEY4].b, 0);
    otc_fb_t fb;
    otc_ui_draw(&ui, &fb);
    CHECK_EQ(lit(&fb, 66, 42, 60, 10), 0); /* key 4's tile: no level bar */
    CHECK(strcmp(ui.label[0], "DSM") == 0);
    dump("key 1 named, key 4 unused");
}

/* Long labels are cut to fit the column. */
static void test_labels(void)
{
    start();
    otc_ui_set_key_label(&ui, 1, "LIGHTING");
    CHECK_EQ(strlen(ui.label[1]), OTC_UI_LABEL_MAX);
    otc_ui_set_key_label(&ui, 9, "X"); /* no such key: ignored */
}

/* Key modes from the menu: key 2 set to momentary talks only while held. */
static void test_key_modes(void)
{
    start();
    tap(&in.menu);
    turn(0, 7); /* Key 2 mode */
    CHECK_EQ(ui.menu_pos, 7);
    CHECK(ui.menu_top > 0); /* scrolled */
    dump("menu scrolled to key 2 mode");
    tap(&in.enter);
    turn(0, -1); /* Auto -> Hold */
    CHECK_EQ(ui.set.value[OTC_UI_SET_MODE2], OTC_KEY_MOMENTARY);
    CHECK(changed & (1u << OTC_UI_SET_MODE2));
    dump("key 2 mode: hold");
    tap(&in.menu);
    tap(&in.menu);
    tap(&in.key[1]); /* a tap no longer latches */
    run(500);
    CHECK_EQ(out.talk_mask, 0);
    in.key[1] = true;
    run(200);
    CHECK_EQ(out.talk_mask, 1u << 1);
    in.key[1] = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(out.talk_mask, 0);
}

/* Enter and Menu held for a second: locked. Dials and the menu do nothing; talk and Reply
 * still work. The same again: unlocked. */
static void test_lock(void)
{
    start();
    in.func = in.menu = true;
    run(OTC_UI_LOCK_MS - 100);
    CHECK(!ui.locked);
    run(200);
    CHECK(ui.locked);
    run(1000); /* still held: no second toggle */
    CHECK(ui.locked);
    in.func = in.menu = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
    dump("locked");

    changed = 0;
    turn(0, 3);
    tap(&in.enter);
    in.func = true;
    turn(1, 2);
    in.func = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(changed, 0);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
    CHECK(strcmp(ui.notice, "Locked: Fn+Menu") == 0);
    tap(&in.key[2]);
    run(500);
    CHECK_EQ(out.talk_mask, 1u << 2);

    in.func = in.menu = true;
    run(OTC_UI_LOCK_MS + 100);
    in.func = in.menu = false;
    run(OTC_UI_TICK_MS);
    CHECK(!ui.locked);
    turn(0, 1);
    CHECK(changed != 0);
}

/* Untouched for the dim time: dim, with the ready lights off. Anything wakes it. */
static void test_dim(void)
{
    start();
    run(3 * OTC_UI_DIM_STEP_MS - OTC_UI_SPLASH_MS - 500); /* counted from power-on */
    CHECK(!out.dim);
    CHECK(out.led[OTC_UI_LED_KEY1].r > 0);
    run(600);
    CHECK(out.dim);
    CHECK_EQ(out.led[OTC_UI_LED_KEY1].r, 0);
    turn(1, 1);
    CHECK(!out.dim);
    /* A call wakes it too. */
    run(3 * OTC_UI_DIM_STEP_MS + 100);
    CHECK(out.dim);
    st.called = true;
    run(OTC_UI_TICK_MS);
    CHECK(!out.dim);
    st.called = false;
    /* "Never" never dims. */
    otc_ui_set_value(&ui, OTC_UI_SET_DIM, 0);
    run(10 * OTC_UI_DIM_STEP_MS);
    CHECK(!out.dim);
}

/* The base says all talk off: latched keys close, a buzz, a notice. */
static void test_talk_off(void)
{
    start();
    tap(&in.key[0]);
    tap(&in.key[3]);
    run(500);
    CHECK_EQ(out.talk_mask, 0x9);
    otc_ui_talk_off(&ui, 0x1); /* key 1 only */
    run(OTC_UI_TICK_MS);
    CHECK_EQ(out.talk_mask, 0x8);
    otc_ui_talk_off(&ui, 0xf);
    int buzz = 0;
    for (int i = 0; i < 25; i++) {
        run(OTC_UI_TICK_MS);
        buzz += out.motor;
    }
    CHECK_EQ(out.talk_mask, 0);
    CHECK(buzz >= 5);
    dump("talk off by base");
}

/* The start-up screen, the name, the talker and a weak signal. */
static void test_screens(void)
{
    setup();
    otc_fb_t fb;
    snprintf(st.name, sizeof st.name, "DSM");
    run(OTC_UI_TICK_MS);
    otc_ui_draw(&ui, &fb);
    dump("start-up");
    CHECK(lit(&fb, 0, 22, OTC_FB_WIDTH, 16) > 50); /* the name, big */
    run(OTC_UI_SPLASH_MS);
    st.activity = 1u << 1;
    st.talker[1] = 7;
    run(OTC_UI_TICK_MS);
    dump("named pack, pack 7 talking on key 2");
    otc_ui_draw(&ui, &fb);
    CHECK(lit(&fb, 0, 56, OTC_FB_WIDTH, 8) > 20);
    /* On USB: the trident left of "93%" (17 pixels wide, ending 2 left of the battery). */
    st.battery_pct = 93;
    st.usb = true;
    run(OTC_UI_TICK_MS);
    otc_ui_draw(&ui, &fb);
    dump("on USB at 93 %");
    CHECK(lit(&fb, OTC_FB_WIDTH - 16 - 17 - 2 - 11, 0, 11, 7) == 29);
    st.usb = false;
    run(OTC_UI_TICK_MS);
    otc_ui_draw(&ui, &fb);
    CHECK(lit(&fb, OTC_FB_WIDTH - 16 - 17 - 2 - 11, 0, 11, 7) == 0);
    st.signal = 1;
    st.activity = 0;
    st.hours_left = 7;
    run(OTC_UI_TICK_MS);
    dump("weak signal");
    tap(&in.menu);
    turn(0, OTC_UI_ITEMS - 4);
    tap(&in.enter);
    dump("info");
}

/* Setup mode and factory reset: only a deliberate 2 s hold of Fn on their page. */
static void test_confirm(void)
{
    start();
    action = OTC_UI_ACTION_NONE;
    tap(&in.menu);
    turn(0, OTC_UI_ITEMS); /* Factory reset, the last */
    /* The press that opens the page, held on, does nothing. */
    in.enter = true;
    run(OTC_UI_CONFIRM_MS + 500);
    in.enter = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.screen, OTC_UI_EDIT);
    CHECK_EQ(action, OTC_UI_ACTION_NONE);
    /* A short press does nothing either. */
    tap(&in.enter);
    CHECK_EQ(action, OTC_UI_ACTION_NONE);
    in.enter = true;
    run(OTC_UI_CONFIRM_MS / 2);
    dump("factory reset, held halfway");
    in.enter = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(action, OTC_UI_ACTION_NONE);
    /* Held the whole time: reset, once. */
    in.enter = true;
    run(OTC_UI_CONFIRM_MS + 100);
    CHECK_EQ(action, OTC_UI_ACTION_FACTORY_RESET);
    action = OTC_UI_ACTION_NONE;
    run(OTC_UI_CONFIRM_MS + 100);
    CHECK_EQ(action, OTC_UI_ACTION_NONE);
    in.enter = false;
    run(OTC_UI_TICK_MS);
    /* Enter leaves; the page above is setup mode. */
    tap(&in.menu);
    CHECK_EQ(ui.screen, OTC_UI_MENU);
    turn(0, -1);
    tap(&in.enter);
    dump("setup mode");
    in.enter = true;
    run(OTC_UI_CONFIRM_MS + 100);
    in.enter = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(action, OTC_UI_ACTION_SETUP);
}

/* "Pair to base" in the menu hands over at once; the pairing screens then need the code
 * confirmed by a deliberate hold of Fn. */
static void test_pair_menu(void)
{
    start();
    action = OTC_UI_ACTION_NONE;
    tap(&in.menu);
    turn(0, OTC_UI_ITEMS - 3); /* Pair to base */
    tap(&in.enter);
    CHECK_EQ(action, OTC_UI_ACTION_PAIR);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
}

static void dump_pair(const otc_ui_pair_t *p, const char *title)
{
    otc_fb_t fb;
    otc_ui_draw_pair(p, &fb);
    CHECK(lit(&fb, 0, 12, OTC_FB_WIDTH, 50) > 30);
    if (getenv("OTC_UI_DUMP")) {
        printf("-- %s\n", title);
        for (int y = 0; y < OTC_FB_HEIGHT; y++) {
            for (int x = 0; x < OTC_FB_WIDTH; x++) {
                putchar(otc_fb_get(&fb, x, y) ? '#' : '.');
            }
            putchar('\n');
        }
    }
}

static otc_ui_pair_do_t pair_run(otc_ui_pair_t *p, uint32_t *t, uint32_t ms, bool cancel, bool accept)
{
    otc_ui_pair_do_t got = OTC_UI_PAIR_NOTHING, d;
    for (uint32_t i = 0; i < ms; i += OTC_UI_TICK_MS) {
        *t += OTC_UI_TICK_MS;
        if ((d = otc_ui_pair_tick(p, cancel, accept, *t)) != OTC_UI_PAIR_NOTHING) {
            got = d;
        }
    }
    return got;
}

static void test_pair_screens(void)
{
    static otc_ui_pair_t p;
    uint32_t t = 1000;
    /* Enter still down from choosing the menu entry: nothing until the code is shown and Enter is
     * pressed again. */
    otc_ui_pair_start(&p, t);
    CHECK_EQ(pair_run(&p, &t, 500, false, true), OTC_UI_PAIR_NOTHING);
    dump_pair(&p, "pair: searching");
    otc_ui_pair_seen(&p, "Stage Left");
    dump_pair(&p, "pair: found");
    otc_ui_pair_found(&p, 427, t);
    CHECK_EQ(pair_run(&p, &t, OTC_UI_PAIR_HOLD_MS + 500, false, true), OTC_UI_PAIR_NOTHING); /* held over */
    dump_pair(&p, "pair: code");
    CHECK_EQ(pair_run(&p, &t, 100, false, false), OTC_UI_PAIR_NOTHING);
    CHECK_EQ(pair_run(&p, &t, OTC_UI_PAIR_HOLD_MS / 2, false, true), OTC_UI_PAIR_NOTHING);
    dump_pair(&p, "pair: holding Enter");
    CHECK_EQ(pair_run(&p, &t, 100, false, false), OTC_UI_PAIR_NOTHING); /* let go early */
    CHECK_EQ(pair_run(&p, &t, OTC_UI_PAIR_HOLD_MS + 40, false, true), OTC_UI_PAIR_ACCEPT);
    otc_ui_pair_done(&p, t);
    dump_pair(&p, "pair: done");
    CHECK_EQ(pair_run(&p, &t, OTC_UI_PAIR_DONE_MS + 40, false, false), OTC_UI_PAIR_EXIT);

    /* Menu refuses the code; Menu again leaves at once. */
    otc_ui_pair_start(&p, t);
    pair_run(&p, &t, 100, false, false);
    otc_ui_pair_found(&p, 9, t);
    CHECK_EQ(pair_run(&p, &t, 100, true, false), OTC_UI_PAIR_CANCEL);
    CHECK_EQ(p.state, OTC_UI_PAIR_FAILED);
    dump_pair(&p, "pair: refused");
    pair_run(&p, &t, 100, false, false);
    CHECK_EQ(pair_run(&p, &t, 40, true, false), OTC_UI_PAIR_EXIT);

    /* Nobody answers the code, or no base turns up: given up, once. */
    otc_ui_pair_start(&p, t);
    otc_ui_pair_found(&p, 1234, t);
    CHECK_EQ(pair_run(&p, &t, OTC_UI_PAIR_CONFIRM_MS + 40, false, false), OTC_UI_PAIR_CANCEL);
    otc_ui_pair_start(&p, t);
    CHECK_EQ(pair_run(&p, &t, OTC_UI_PAIR_SEARCH_MS - 100, false, false), OTC_UI_PAIR_NOTHING);
    CHECK_EQ(pair_run(&p, &t, 200, false, false), OTC_UI_PAIR_CANCEL);
    CHECK(strcmp(p.why, "No base found") == 0);
}

/* Setup mode's screen: the QR code on a lit square, the hotspot's name and password beside it. */
static void test_setup_screen(void)
{
    static otc_ui_setup_t s;
    otc_fb_t fb;
    memset(&s, 0, sizeof s);
    s.ssid = "OTC-A1B2C3";
    s.password = "k7mpx2qa";
    s.address = "10.0.0.1";
    s.line = "1 connected";
    s.qr_size = 29;
    for (int y = 0; y < 29; y++) {
        for (int x = 0; x < 29; x++) {
            /* finder patterns in three corners, a checker in between */
            int fx = x < 7 ? x : x >= 22 ? x - 22 : -1, fy = y < 7 ? y : y >= 22 ? y - 22 : -1;
            bool finder = fx >= 0 && fy >= 0 && !(x >= 22 && y >= 22);
            bool dark = finder ? (fx == 0 || fx == 6 || fy == 0 || fy == 6 || (fx >= 2 && fx <= 4 && fy >= 2 && fy <= 4))
                               : ((x + y) % 3 == 0);
            otc_ui_setup_qr_set(&s, x, y, dark);
        }
    }
    otc_ui_draw_setup(&s, &fb);
    CHECK(otc_fb_get(&fb, 0, 0));   /* quiet zone lit */
    CHECK(otc_fb_get(&fb, 63, 63));
    CHECK(!otc_fb_get(&fb, 3, 3));  /* the top-left finder's corner, dark: (64 - 58) / 2 = 3 */
    CHECK(otc_fb_get(&fb, 5, 5));   /* inside the finder's ring, lit */
    CHECK(lit(&fb, 67, 9, 60, 8) > 20); /* the SSID */
    CHECK(lit(&fb, 67, 28, 60, 8) > 20); /* the password */
    if (getenv("OTC_UI_DUMP")) {
        printf("-- setup mode screen\n");
        for (int y = 0; y < OTC_FB_HEIGHT; y++) {
            for (int x = 0; x < OTC_FB_WIDTH; x++) {
                putchar(otc_fb_get(&fb, x, y) ? '#' : '.');
            }
            putchar('\n');
        }
    }
}

/* Lit pixels in key k's level bar (ui_draw.c's tile layout). */
static int level_bar(const otc_fb_t *fb, int k)
{
    int x = (k / 2) * (OTC_FB_WIDTH / 2) + 1, y = 10 + (k % 2) * 23;
    return lit(fb, x + 4, y + 12, OTC_FB_WIDTH / 2 - 2 - 8, 7);
}

/* Key profiles from the base: key 1 on CH 5, key 2 with no channel, key 3 talk only on CH 3,
 * key 4 listen only on CH 16. */
static void test_key_profiles(void)
{
    start();
    CHECK(strcmp(ui.label[0], "CH 1") == 0 && strcmp(ui.label[3], "CH 4") == 0);
    CHECK_EQ(ui.selected[1], 2);
    otc_ui_set_key_profile(&ui, 0, 4, true, true);
    otc_ui_set_key_profile(&ui, 1, 8, false, false);
    otc_ui_set_key_profile(&ui, 2, 2, true, false);
    otc_ui_set_key_profile(&ui, 3, 15, false, true);
    otc_ui_set_key_profile(&ui, 9, 0, false, false); /* no such key: ignored */
    CHECK(strcmp(ui.label[0], "CH 5") == 0);
    CHECK(strcmp(ui.label[1], "") == 0);
    CHECK(strcmp(ui.label[2], "CH 3") == 0);
    CHECK(strcmp(ui.label[3], "CH 16") == 0);
    CHECK_EQ(ui.selected[1], 3); /* key 3 has no level: the right dial moved to key 4 */
    turn(1, 2);
    CHECK_EQ(ui.set.value[OTC_UI_SET_LEVEL4], 12);

    /* Lights: ready on the keys that talk, nothing on the others until someone talks there. */
    st.activity = 0x8;
    run(OTC_UI_TICK_MS);
    CHECK(out.led[OTC_UI_LED_KEY1].r > 0 && out.led[OTC_UI_LED_KEY1].g > 0); /* dim white */
    CHECK_EQ(out.led[OTC_UI_LED_KEY2].r + out.led[OTC_UI_LED_KEY2].g + out.led[OTC_UI_LED_KEY2].b, 0);
    CHECK(out.led[OTC_UI_LED_KEY3].r > 0 && out.led[OTC_UI_LED_KEY3].g > 0);
    CHECK(out.led[OTC_UI_LED_KEY4].g > 0 && out.led[OTC_UI_LED_KEY4].r == 0); /* green: someone on CH 16 */
    st.activity = 0;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(out.led[OTC_UI_LED_KEY4].r + out.led[OTC_UI_LED_KEY4].g + out.led[OTC_UI_LED_KEY4].b, 0);

    /* Tiles: a level bar only on the keys that listen. */
    otc_fb_t fb;
    otc_ui_draw(&ui, &fb);
    CHECK(level_bar(&fb, 0) > 0);
    CHECK_EQ(level_bar(&fb, 1), 0);
    CHECK_EQ(level_bar(&fb, 2), 0);
    CHECK(level_bar(&fb, 3) > 0);
    dump("key 1 on CH 5, key 2 unused, key 3 talk only, key 4 listen only");

    /* Key 3 talks, and leaves the right dial on key 4. */
    tap(&in.key[2]);
    CHECK_EQ(out.talk_mask, 0x4);
    CHECK_EQ(ui.selected[1], 3);
    run(1000);
    tap(&in.key[2]);
    run(1000);
    CHECK_EQ(out.talk_mask, 0);

    /* Key 4 listens only: no talk, no call, a notice. */
    tap(&in.key[3]);
    CHECK_EQ(out.talk_mask, 0);
    CHECK(strcmp(ui.notice, "Listen only") == 0);
    tap(&in.key[3]);
    CHECK_EQ(out.call_mask, 0);
    CHECK_EQ(out.talk_mask, 0);
    dump("key 4 pressed: listen only");

    /* Key 2 has no channel: nothing at all, and the left dial stays on key 1. */
    run(OTC_UI_NOTICE_MS + 500);
    tap(&in.key[1]);
    CHECK_EQ(out.talk_mask, 0);
    CHECK(!(ui.notice_until > now));
    CHECK_EQ(ui.selected[0], 0);

    /* A key that loses its talk while open closes. */
    run(1000);
    tap(&in.key[0]);
    CHECK_EQ(out.talk_mask, 0x1);
    otc_ui_set_key_profile(&ui, 0, 4, false, true);
    run(OTC_UI_TICK_MS);
    CHECK_EQ(out.talk_mask, 0);

    /* Enter to the default. */
    for (uint8_t k = 0; k < OTC_UI_KEYS; k++) {
        otc_ui_set_key_profile(&ui, k, k, true, true);
    }
    CHECK(strcmp(ui.label[1], "CH 2") == 0);
    run(1000);
    tap(&in.key[3]);
    CHECK_EQ(out.talk_mask, 0x8);
}

/* The hidden game, Cable Run. A simple player for it: head for the tape, never straight into
 * the edge or the cable. Returns the dial clicks to send this tick. */
static int cable_bot(void)
{
    const otc_ui_game_t *g = &ui.game;
    if (g->turns[0] != 0) {
        return 0;
    }
    uint16_t at = g->body[g->head];
    int col = at % OTC_UI_GAME_COLS, row = at / OTC_UI_GAME_COLS;
    int fc = g->food % OTC_UI_GAME_COLS, fr = g->food / OTC_UI_GAME_COLS;
    static const int dc[4] = {1, 0, -1, 0}, dr[4] = {0, 1, 0, -1};
    int best = 0, best_dist = 1 << 30; /* nothing free: carry on and tangle */
    for (int t = -1; t <= 1; t++) { /* left, straight, right */
        int d = (g->dir + 4 + t) % 4, c = col + dc[d], r = row + dr[d];
        bool free = c >= 0 && c < OTC_UI_GAME_COLS && r >= 0 && r < OTC_UI_GAME_ROWS;
        for (int i = 0; free && i < g->length - 1; i++) {
            free = g->body[(g->head + OTC_UI_GAME_CELLS - i) % OTC_UI_GAME_CELLS] != r * OTC_UI_GAME_COLS + c;
        }
        int dist = abs(c - fc) + abs(r - fr) + (t != 0); /* rather straight on, all else equal */
        if (free && dist < best_dist) {
            best_dist = dist;
            best = t;
        }
    }
    return best;
}

/* Fn and Enter held on Info open it; the dials steer; tape makes the cable longer; the edge
 * tangles it; Menu leaves; a call closes it; the talk keys and the volume work throughout. */
static void test_game(void)
{
    start();
    tap(&in.menu);
    turn(0, OTC_UI_ITEMS - 4); /* Info */
    tap(&in.enter);
    CHECK_EQ(ui.screen, OTC_UI_EDIT);
    in.func = true;
    in.enter = true;
    run(OTC_UI_GAME_HOLD_MS - 200);
    CHECK_EQ(ui.screen, OTC_UI_EDIT);
    run(400);
    CHECK_EQ(ui.screen, OTC_UI_GAME);
    in.func = in.enter = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.game.state, OTC_UI_GAME_READY);
    dump("game: ready");

    tap(&in.enter);
    CHECK_EQ(ui.game.state, OTC_UI_GAME_RUN);
    otc_ui_game_t *g = &ui.game;
    /* Clockwise turns right: heading right, now down. */
    uint16_t at = g->body[g->head];
    g->food = 0; /* out of the way */
    turn(0, 1);
    run(300);
    CHECK_EQ(g->dir, 1);
    CHECK_EQ(g->body[g->head] / OTC_UI_GAME_COLS, at / OTC_UI_GAME_COLS + 1);
    /* Tape straight ahead: collected, one longer. */
    at = g->body[g->head];
    g->food = (uint16_t)(at + OTC_UI_GAME_COLS);
    run(300);
    CHECK_EQ(g->score, 1);
    CHECK_EQ(g->length, 5);
    CHECK(g->food != at + OTC_UI_GAME_COLS);
    /* Fn and a dial: the volume, not a turn. */
    int32_t vol = ui.set.value[OTC_UI_SET_VOLUME];
    in.func = true;
    turn(1, 2);
    in.func = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.set.value[OTC_UI_SET_VOLUME], vol + 2);
    CHECK_EQ(g->turns[0], 0);
    CHECK_EQ(g->dir, 1);
    /* The player collects plenty of tape, a talk key held for a while on the way. */
    for (int i = 0; i < 20000 && g->state == OTC_UI_GAME_RUN && g->score < 12; i++) {
        in.key[0] = i >= 50 && i < 80;
        turn(0, cable_bot());
        if (i == 79) {
            CHECK_EQ(out.talk_mask, 1u << 0); /* the talk keys talk mid-game */
        }
    }
    in.key[0] = false;
    CHECK(g->score >= 12); /* a greedy player boxes itself in sooner or later */
    dump("game: running");
    /* Left alone, it runs into something. */
    for (int i = 0; i < 2000 && g->state == OTC_UI_GAME_RUN; i++) {
        run(OTC_UI_TICK_MS);
    }
    CHECK_EQ(g->state, OTC_UI_GAME_OVER);
    CHECK_EQ(g->best, g->score);
    dump("game: over");

    run(800);
    tap(&in.enter); /* again */
    CHECK_EQ(g->state, OTC_UI_GAME_RUN);
    CHECK_EQ(g->score, 0);
    tap(&in.menu); /* leave, back to Info */
    CHECK_EQ(ui.screen, OTC_UI_EDIT);

    /* A call closes the game. */
    in.func = in.enter = true;
    run(OTC_UI_GAME_HOLD_MS + 100);
    in.func = in.enter = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.screen, OTC_UI_GAME);
    st.called = true;
    st.caller_id = 4;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
    st.called = false;
}

/* The first-run screen: stays until a choice, a dial moves, Enter picks; talk keys still work. */
static void test_welcome(void)
{
    start();
    otc_ui_welcome(&ui);
    action = OTC_UI_ACTION_NONE;
    run(OTC_UI_MENU_IDLE_MS + 1000);
    CHECK_EQ(ui.screen, OTC_UI_WELCOME); /* does not close by itself */
    dump("first run");
    tap(&in.menu); /* Menu does not leave it */
    CHECK_EQ(ui.screen, OTC_UI_WELCOME);
    in.key[1] = true;
    run(1000);
    CHECK_EQ(out.talk_mask, 1u << 1);
    in.key[1] = false;
    run(OTC_UI_TICK_MS);
    tap(&in.enter);
    CHECK_EQ(action, OTC_UI_ACTION_PAIR);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
    otc_ui_welcome(&ui);
    turn(0, 1);
    tap(&in.enter);
    CHECK_EQ(action, OTC_UI_ACTION_SETUP);
    otc_ui_welcome(&ui);
    turn(1, 5);
    tap(&in.enter);
    CHECK_EQ(action, OTC_UI_ACTION_WELCOME_SKIP);
}

int main(void)
{
    test_dials_follow_last_key();
    test_menu_button();
    test_menu();
    test_talk_in_menu();
    test_call();
    test_lights();
    test_labels();
    test_key_modes();
    test_lock();
    test_dim();
    test_talk_off();
    test_screens();
    test_confirm();
    test_pair_menu();
    test_pair_screens();
    test_setup_screen();
    test_key_profiles();
    test_game();
    test_welcome();
    return TEST_RESULT();
}
