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

/* The audio setting a stored setting drives, or -1 for the headset (handled by the caller). */
int pack_setting_audio_id(pack_setting_t which);

#endif /* PACK_SETTINGS_H */
