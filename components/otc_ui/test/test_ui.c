/* The beltpack UI (ui.h). Set OTC_UI_DUMP=1 to print each screen as text. */
#include <stdlib.h>
#include <string.h>

#include "otc/ui.h"
#include "otc_test.h"

static otc_ui_t ui;
static otc_ui_input_t in;
static otc_ui_status_t st;
static otc_ui_out_t out;
static uint32_t now;
static uint32_t changed; /* every change since the last reset */

static void setup(void)
{
    otc_ui_settings_t s = {
        .value = {-10, 10, 10, 10, 10, 4, 0, 8, 6},
        .min = {-57, 0, 0, 0, 0, 0, 0, 0, 1},
        .max = {6, 15, 15, 15, 15, 8, 2, 24, 8},
    };
    now = 1000;
    otc_ui_init(&ui, &s, OTC_KEY_AUTO, now);
    memset(&in, 0, sizeof in);
    memset(&st, 0, sizeof st);
    st.link = OTC_UI_LINK_CONNECTED;
    st.pack_id = 3;
    st.signal = 3;
    st.battery_pct = 80;
    changed = 0;
}

/* Run for `ms` with the inputs as they are; dial turns count once. */
static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += OTC_UI_TICK_MS) {
        now += OTC_UI_TICK_MS;
        otc_ui_tick(&ui, &in, &st, now, &out);
        changed |= out.changed;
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
    setup();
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

/* Menu held and turned: the volume, and no menu. A quick tap: the menu. */
static void test_menu_button(void)
{
    setup();
    in.menu = true;
    run(200);
    turn(0, 3);
    turn(1, -1);
    run(1000);
    in.menu = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.set.value[OTC_UI_SET_VOLUME], -8);
    CHECK(changed == (1u << OTC_UI_SET_VOLUME)); /* the key levels did not move */
    CHECK_EQ(ui.screen, OTC_UI_HOME);
    dump("volume while Menu held");

    /* Even a short press that turned is not a tap. */
    in.menu = true;
    turn(0, 1);
    in.menu = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.screen, OTC_UI_HOME);

    /* A long press with no turn does nothing. */
    in.menu = true;
    run(OTC_UI_TAP_MS + 100);
    in.menu = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(ui.screen, OTC_UI_HOME);

    tap(&in.menu);
    CHECK_EQ(ui.screen, OTC_UI_MENU);
    tap(&in.menu);
    CHECK_EQ(ui.screen, OTC_UI_HOME);
}

/* Through the menu: move, pick, set, confirm, back out; and it closes by itself. */
static void test_menu(void)
{
    setup();
    tap(&in.menu);
    dump("menu");
    turn(0, 1); /* Sidetone */
    CHECK_EQ(ui.menu_pos, 1);
    turn(1, 20);
    CHECK_EQ(ui.menu_pos, OTC_UI_ITEMS - 1); /* stops at the end */
    turn(1, -4);                            /* back to Sidetone */
    changed = 0;
    tap(&in.func);
    CHECK_EQ(ui.screen, OTC_UI_EDIT);
    turn(0, -2);
    CHECK_EQ(ui.set.value[OTC_UI_SET_SIDETONE], 2);
    CHECK(changed == (1u << OTC_UI_SET_SIDETONE));
    dump("editing sidetone");
    tap(&in.func);
    CHECK_EQ(ui.screen, OTC_UI_MENU);
    tap(&in.back);
    CHECK_EQ(ui.screen, OTC_UI_HOME);

    /* The Info page sets nothing. */
    tap(&in.menu);
    turn(0, OTC_UI_ITEMS);
    tap(&in.func);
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
    setup();
    tap(&in.menu);
    in.key[2] = true;
    run(1000); /* a hold: momentary */
    CHECK_EQ(out.talk_mask, 1u << 2);
    CHECK_EQ(ui.screen, OTC_UI_MENU);
    in.key[2] = false;
    run(OTC_UI_TICK_MS);
    CHECK_EQ(out.talk_mask, 0);

    /* A tap latches, at home too; the label shows it. */
    tap(&in.back);
    tap(&in.key[0]);
    run(500);
    CHECK_EQ(out.talk_mask, 1u << 0);
    CHECK(out.led[OTC_UI_LED_KEY1].r > 0 && out.led[OTC_UI_LED_KEY1].g == 0);
    otc_fb_t fb;
    otc_ui_draw(&ui, &fb);
    CHECK(lit(&fb, 1, 10, 30, 9) > 150);  /* key 1's label inverted */
    CHECK(lit(&fb, 33, 10, 30, 9) < 60); /* key 2's not */
    dump("key 1 latched");
}

/* A call coming in: buzz three times, flash the keys, show who; Function replies. */
static void test_call(void)
{
    setup();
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
    run(200);
    CHECK(out.reply);
    dump("reply held");
    in.func = false;
    run(OTC_UI_TICK_MS);
    CHECK(!out.reply);

    /* Shown for a while after, then gone; Back forgets the caller. */
    CHECK(ui.call_shown);
    run(OTC_UI_CALL_SHOWN_MS);
    CHECK(!ui.call_shown);
    tap(&in.back);
    CHECK_EQ(ui.last_caller, 0);
    in.func = true;
    run(100);
    CHECK(!out.reply);
    in.func = false;
}

/* The status lights and the brightness setting. */
static void test_lights(void)
{
    setup();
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
    otc_ui_set_key(&ui, 3, "", OTC_KEY_OFF);
    otc_ui_set_key(&ui, 0, "DSM", OTC_KEY_AUTO);
    run(OTC_UI_TICK_MS);
    CHECK_EQ(out.led[OTC_UI_LED_KEY4].r + out.led[OTC_UI_LED_KEY4].g + out.led[OTC_UI_LED_KEY4].b, 0);
    otc_fb_t fb;
    otc_ui_draw(&ui, &fb);
    CHECK_EQ(lit(&fb, 96, 19, 32, 34), 0);
    CHECK(strcmp(ui.label[0], "DSM") == 0);
    dump("key 1 named, key 4 unused");
}

/* Long labels are cut to fit the column. */
static void test_labels(void)
{
    setup();
    otc_ui_set_key(&ui, 1, "LIGHTING", OTC_KEY_LATCH);
    CHECK_EQ(strlen(ui.label[1]), OTC_UI_LABEL_MAX);
    CHECK_EQ(ui.keys[1].mode, OTC_KEY_LATCH);
    otc_ui_set_key(&ui, 9, "X", OTC_KEY_LATCH); /* no such key: ignored */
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
    return TEST_RESULT();
}
