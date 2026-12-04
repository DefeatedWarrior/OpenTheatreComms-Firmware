/*
 * The beltpack's stored settings: what they are, their defaults, and how they reach the
 * audio task. Kept in NVS (namespace "pack"), loaded at start-up, saved on every change.
 */
#ifndef PACK_SETTINGS_H
#define PACK_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

#include "audio.h"
#include "otc/settings.h"

typedef enum {
    PS_HEADSET, /* 0 = by jack sense, 1 = XLR, 2 = 3.5 mm */
    PS_GAIN_XLR,
    PS_GAIN_JACK,
    PS_BOOST_XLR,
    PS_BOOST_JACK,
    PS_VOLUME,
    PS_SIDETONE,
    PS_BITRATE,
    PS_COMPLEXITY,
    PS_FEC,
    PS_VBR,
    PS_BAND,
    PS_DEPTH,
    PS_LEVEL1, /* listen level of talk key 1..4, 0..15 (set with the dials) */
    PS_LEVEL2,
    PS_LEVEL3,
    PS_LEVEL4,
    PS_BRIGHT, /* screen and lights, 1..8 */
    PS_DIM,    /* dim after this many 10 s untouched, 0 = never */
    PS_MODE1,  /* talk key 1..4 mode: 0 latch, 1 momentary, 2 auto, 3 off */
    PS_MODE2,
    PS_MODE3,
    PS_MODE4,
    PS_OFF_MV, /* switch off when the cell stays below this, mV (otc/battery.h) */
    PS_COUNT
} pack_setting_t;

#define PS_HEADSET_AUTO 0
#define PS_HEADSET_XLR 1
#define PS_HEADSET_JACK 2

/* Open the store and load every setting (defaults for anything missing or no longer
 * allowed). Never fails: without a store the defaults are used and changes are not kept. */
void pack_settings_init(void);

otc_settings_t *pack_settings(void);

int32_t pack_setting(pack_setting_t which);

/* The audio task's settings from the stored ones. `jack_in_use` decides the headset when the
 * headset setting is "by jack sense". */
void pack_settings_to_audio(audio_settings_t *out, bool jack_in_use);

/* The audio setting a stored setting drives, or -1 for one that is not an audio setting
 * (the headset, handled by the caller; levels and brightness, handled by the UI task). */
int pack_setting_audio_id(pack_setting_t which);

/* Carry out a setting just changed (main.c): to the audio task, or picked up by the UI task.
 * False if it could not be applied now (audio not running). */
bool pack_apply_setting(pack_setting_t which, int32_t v);

/* Jack sense's verdict: a 3.5 mm headset with a mic is plugged in (main.c). */
bool pack_jack_present(void);

/* The headset in use: true for 3.5 mm, false for XLR. */
bool pack_headset_is_jack(void);

#endif /* PACK_SETTINGS_H */
