/*
 * What makes this pack itself, kept in NVS (namespace "device"), and the restarts that change
 * what it does:
 *
 *   Pairing      the network ID and 16-byte network key of the base it belongs to. A pack
 *                never paired uses the development network (not a secret), so the bench
 *                set-up keeps working.
 *   Name         a name of its own (up to 12 characters), shown until the base sends one.
 *   Key profile  each key's channel, and whether it talks and listens there, as a base last
 *                gave it (protocol.h), so the tiles are right from switch-on.
 *   Setup mode   a restart into the Wi-Fi set-up mode (setup_mode.c) instead of the show.
 *   Factory reset  everything in NVS erased (settings, pairing, name, key profile), then a restart.
 */
#ifndef DEVICE_H
#define DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "otc/protocol.h"

#define DEVICE_NAME_MAX OTC_NAME_MAX_BYTES

/* Load from NVS (after pack_settings_init, which starts NVS). */
void device_init(void);

/* The network to use; false if not paired (the development network is given). */
bool device_net(uint16_t *net_id, uint8_t key[OTC_KEY_BYTES]);
/* Store a pairing; the radio uses it the next time it starts its link (radio_pair_stop, or a
 * restart). False if it could not be stored. */
bool device_set_net(uint16_t net_id, const uint8_t key[OTC_KEY_BYTES]);
bool device_clear_net(void);

/* The pack's own name, "" if none. */
const char *device_name(void);
/* Printable ASCII only, at most DEVICE_NAME_MAX characters. False if refused or not stored. */
bool device_set_name(const char *name);

/* The key profile in use (OTC_KEY_PROFILE_BYTES): the last one a base gave, else the default
 * (key n on channel n-1, talking and listening). */
void device_key_profile(uint8_t out[OTC_KEY_PROFILE_BYTES]);
/* Use and keep a profile a base gave. Writes flash only when it differs from the one in use.
 * False if it is not a valid profile, or could not be stored (it is still used). */
bool device_set_key_profile(const uint8_t profile[OTC_KEY_PROFILE_BYTES]);

/* True once, at start-up, when the last restart asked for setup mode. */
bool device_setup_requested(void);
/* Restart into setup mode, or into the show. Do not return. */
void device_restart_into_setup(void);
/* Restart into the show with the pairing screens already open (from setup mode's page). */
void device_restart_into_pairing(void);
bool device_pair_requested(void);
/* A new or factory-reset pack, not paired, that has not answered the first-run screen yet. */
bool device_needs_welcome(void);
void device_set_welcomed(void);
void device_restart(void);
/* Hold the power on (PWR_HOLD high, kept through a restart), or let go of it. */
void device_power_hold(bool on);
/* Quiet the audio and lights and let go of the power. Does not return (the pack stays on
 * while the side button is held, then drops). */
void device_power_off(void);

/* Erase NVS and restart. Does not return. */
void device_factory_reset(void);

/* The watchdog is about to restart the pack because this task stopped: the next start records it. */
void device_note_stuck(const char *task);
/* Restarts after a crash, watchdog or brownout since the count was cleared, and the latest. */
uint32_t device_faults(const char **last);
/* Keep the watchdog fed while a test command (bench, timing) holds up the radio or audio task. */
void device_watch_hold(bool hold);
/* Call from the main loop every 20 ms: feeds the task watchdog while every task is alive. */
void device_watch_poll(uint32_t now);

/* 32 hex digits to a key; false if not that. */
bool device_parse_key(const char *s, uint8_t key[OTC_KEY_BYTES]);

/* Console: pair, name, setup, factory_reset. */
void device_register(void);

#endif /* DEVICE_H */
