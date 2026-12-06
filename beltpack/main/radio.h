/*
 * Beltpack radio task: the link logic (common/pack_link.h) carried out on the LR2021, on
 * core 0 at the highest priority, timed by the frame timer.
 *
 * It finds a base, joins it, and every frame sends the latest Opus frame from the audio task
 * in its uplink slot and hands the downlink's audio back to the audio task. Nothing here
 * waits on anything but the radio and the clock; the audio task and the console reach it
 * only through fixed queues and a status copy.
 *
 * Instead of the LR2021 it can run against a virtual base station on this chip (`radio sim`):
 * a real otc_cell, with its own drifting clock, that hears what this pack sends at the moment
 * the task sends it and answers on time. The pack's side is the real task with real timing;
 * only the air is arithmetic. The base echoes the pack's own audio back in its downlink, so
 * with a headset the whole path mic -> uplink -> base -> downlink -> earpiece can be heard.
 *
 * Until the base station firmware exists, a second beltpack can be the base (`radio base`):
 * the same cell logic on its own LR2021, so two packs can test the link over the real air.
 *
 * Pairing (docs/PROTOCOL.md, "Pairing"): radio_pair_start() makes the link look for a base in
 * pairing mode and swap keys with it; the base's answer turns up in the status for the UI task
 * to check (X25519 never runs here). The virtual and test bases can be put into pairing mode
 * from the console (`radio pair`); a worker task does their sums and prints the code.
 */
#ifndef BELTPACK_RADIO_H
#define BELTPACK_RADIO_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_console.h"
#include "otc/pack_link.h"
#include "otc/pair.h"

typedef enum {
    RADIO_BACKEND_LR2021 = 0,
    RADIO_BACKEND_VIRTUAL = 1,
    RADIO_BACKEND_OFF = 2,  /* paused: the frame timer is free for the `timing` test */
    RADIO_BACKEND_BASE = 3, /* this pack acts as a base on its LR2021, for testing two packs */
} radio_backend_t;

typedef struct {
    radio_backend_t backend;
    bool radio_ok;            /* LR2021 started (or the virtual base is in use) */
    otc_link_state_t state;
    uint8_t pack_id, slot, cell_id, antenna;
    int16_t rssi_dbm[2];      /* averaged beacon strength per antenna */
    uint8_t loss;             /* downlinks missed in the last 16 frames */
    uint8_t talk_mask;
    uint8_t call_mask;        /* keys calling */
    bool reply;               /* Function held: talking to the last caller */
    uint8_t battery_pct;      /* as sent in the uplink */
    bool charging;
    uint8_t levels[4];        /* listen levels sent to the base, 0..15 */
    /* from the latest downlink */
    bool called;              /* someone is calling this pack */
    uint8_t caller_id, call_keys, activity;
    uint32_t downlinks_heard;
    uint8_t base_levels[4];     /* listen levels the base last set */
    uint32_t base_levels_count; /* how many times it has set them */
    char name[OTC_NAME_MAX_BYTES + 1]; /* this pack's name from the base, "" for none */
    uint8_t talk_off_keys;      /* keys the base last switched off */
    uint32_t talk_off_count;    /* how many times it has */
    uint8_t talkers[4];         /* pack talking on each key's channel, 0 none */
    uint8_t key_profile[OTC_KEY_PROFILE_BYTES]; /* the base's latest KEY_PROFILE (protocol.h) */
    uint32_t key_profile_count; /* how many it has sent: the UI task shows and keeps each */
    otc_pack_link_stats_t link;
    /* timing: how late the task was for the moment it had to act, microseconds */
    int32_t late_max_us;
    uint32_t late_over;       /* times it was too late and skipped */
    uint32_t late_over_tx;    /* of those, sends (the rest are listens) */
    uint16_t prep_max_us[2];  /* longest the slow half took (frequency, packet, FIFO): send, listen */
    int16_t tx_overhead_us[2]; /* a send took its airtime plus this: least, most */
    uint32_t tx_overhead_n;
    /* radio health */
    uint32_t radio_errors;    /* commands the LR2021 did not accept */
    uint32_t radio_restarts;
    uint32_t irq_timeouts;    /* a packet started but never finished */
    uint32_t down_queue_full; /* downlink audio the audio task had no room for */
    uint32_t ctrl_received;
    uint8_t ctrl_last_type;
    uint32_t stack_free;
    /* virtual or test base only */
    uint32_t v_uplinks, v_uplinks_lost, v_joins;
    /* where packs' packets arrived against where expected, us, late positive: least, most, latest */
    int16_t v_arrival_us[3];
    uint32_t v_arrivals;
    bool v_pair_open;         /* in pairing mode */
    /* pairing (radio_pair_start) */
    bool pairing;
    char pair_name[OTC_NAME_MAX_BYTES + 1]; /* the base found in pairing mode, "" none yet */
    uint32_t pair_answers;    /* counts the base's answers: a new one when it changes */
    uint16_t pair_net_id;     /* the latest answer, its network */
    uint8_t pair_answer[OTC_PAIR_ANSWER_LEN];
} radio_status_t;

/* Start the radio task. It keeps trying to start the LR2021 if it is not there, and never
 * stops audio or the console whatever the radio does. */
void radio_start(void);

void radio_get_status(radio_status_t *out);
/* Goes up every time round the radio task's loop (at least twice a second while it runs). */
uint32_t radio_heartbeat(void);

/* Talk keys held open (bit n = key n+1). Until the pack's keys are wired in, set from the
 * console; audio is sent only while one is open. */
void radio_set_talk(uint8_t mask);

/* From the UI: keys talking and calling, and Reply. False if the radio task's queue is full
 * (never waits; try again next tick). */
bool radio_set_keys(uint8_t talk, uint8_t call, bool reply);

/* Charge, for the uplink. */
bool radio_set_battery(uint8_t pct, bool charging);

/* Listen levels of keys 1..4 (0..15), sent to the base as a LEVELS control message. */
bool radio_set_levels(const uint8_t levels[4]);

/* Look for a base in pairing mode and send it this X25519 public key (pair.h). The answer
 * shows in the status (pair_answers). False if the queue is full. */
bool radio_pair_start(const uint8_t pub[OTC_PAIR_PUB_BYTES]);
/* Back to the network device_net() gives, which may just have changed. */
bool radio_pair_stop(void);

/* Stop the link and release the frame timer (true), or carry on as before (false). Pausing
 * waits for the task to stop; false if it did not. */
bool radio_pause(bool pause);

/* Adds the `radio` console command. */
void radio_register(void);

#endif /* BELTPACK_RADIO_H */
