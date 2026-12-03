/*
 * A beltpack's radio link: finds a cell, joins it, and runs its slot every frame.
 *
 *   SCAN       parked on one channel at a time, listening for any beacon of our network
 *   JOIN       locked to a cell's beacons, asking for a slot in the join slot
 *   CONNECTED  sending an uplink and receiving a downlink every frame
 *
 * Losing the beacon lock (half a second without one) goes back to SCAN; the base giving our
 * slot to nobody (or someone else) goes back to JOIN. After a short outage, if the base still
 * lists us in our slot, the pack goes straight back to CONNECTED without joining again.
 *
 * Pairing (otc_pack_link_pair_start): the same states, but the link looks for a base whose
 * beacon says it is in pairing mode (any network: the pack cannot check tags yet), says hello
 * in its join slot, and in the slot it is given sends its public key until the base's answer
 * arrives (hook on_pair_answer). The application checks the answer and the code, stores the
 * network, and starts the link again normally.
 *
 * Beacons are heard on antennas A and B in turn; uplinks and downlinks use whichever has
 * recently been stronger.
 *
 * The radio task drives it (radio_op.h): otc_pack_link_next() for the next operation, carry it
 * out, otc_pack_link_done() with the result, repeat. The application is called back from
 * inside those two functions, on the radio task: the hooks must be quick and must not block
 * (on the ESP32-S3 they copy into fixed queues).
 *
 * No heap; everything lives in the otc_pack_link_t.
 */
#ifndef OTC_PACK_LINK_H
#define OTC_PACK_LINK_H

#include "otc/crypto.h"
#include "otc/ctrl.h"
#include "otc/protocol.h"
#include "otc/radio_op.h"
#include "otc/sync.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t net_id;
    uint8_t key[OTC_KEY_BYTES];
    uint8_t uid[OTC_UID_BYTES];
    uint8_t n_channels; /* the band's channel count (hop.h) */
    otc_sync_config_t sync;
    uint8_t join_wait_frames; /* frames to wait for a join answer before asking again */
} otc_pack_link_config_t;

otc_pack_link_config_t otc_pack_link_default_config(void);

typedef struct {
    void *ctx;
    /* Fill in the application's part of this frame's uplink: keys, calls, reply, battery,
     * charging, audio. The link fills in the rest. Pointers must stay valid until the next
     * call into the link. */
    void (*fill_uplink)(void *ctx, uint32_t frame, otc_uplink_t *u);
    /* This frame's downlink arrived. Pointers valid only during the call. */
    void (*on_downlink)(void *ctx, uint32_t frame, const otc_downlink_t *d);
    /* This frame's downlink did not arrive (play loss concealment). */
    void (*on_downlink_lost)(void *ctx, uint32_t frame);
    /* A new control message from the base. */
    void (*on_ctrl)(void *ctx, const otc_ctrl_block_t *b);
    /* A random number, for join nonces and backoff. */
    uint32_t (*random)(void *ctx);
    /* Pairing: the base's answer arrived (once per pairing). `net_id` is the base's network.
     * Called on the radio task: copy it, do the X25519 elsewhere. NULL if never pairing. */
    void (*on_pair_answer)(void *ctx, uint16_t net_id, const uint8_t answer[OTC_PAIR_ANSWER_LEN]);
} otc_pack_link_hooks_t;

typedef enum {
    OTC_LINK_SCAN = 0,
    OTC_LINK_JOIN = 1,
    OTC_LINK_CONNECTED = 2,
} otc_link_state_t;

typedef enum {
    PL_PHASE_BEACON = 0,
    PL_PHASE_JOIN,
    PL_PHASE_UP,
    PL_PHASE_DOWN,
} otc_pack_link_phase_t;

typedef struct {
    uint32_t beacons, beacons_missed;
    uint32_t downlinks, downlinks_lost;
    uint32_t uplinks, uplinks_skipped;
    uint32_t joins_sent, joins_accepted;
    uint32_t scans;       /* times the link went back to scanning */
    uint32_t slot_losses; /* times the base no longer listed us */
    uint32_t bad_tags;    /* beacons or downlinks that failed their check: not ours, or forged */
    uint32_t stale_beacons; /* genuine beacons with the wrong frame counter: replayed, or a restarted base */
    uint32_t pair_hellos;   /* pairing hellos sent */
} otc_pack_link_stats_t;

typedef struct {
    otc_pack_link_config_t cfg;
    otc_pack_link_hooks_t hooks;
    otc_link_state_t state;
    otc_pack_link_phase_t phase;
    otc_sync_t sync;
    otc_frame_plan_t plan;
    bool plan_ok;
    uint32_t frame;    /* frame being run */
    uint8_t cell_id;   /* cell locked to */
    uint32_t hop_seed;
    uint8_t scan_channel;
    bool scan_active;       /* parked on scan_channel until scan_until_us */
    uint32_t scan_until_us;
    bool beacon_heard; /* in the frame being run */
    otc_beacon_t beacon;
    /* joining */
    uint32_t nonce;      /* of the request out, 0 if none since we were last connected */
    uint32_t join_frame; /* the frame that request went in */
    uint32_t join_wait; /* frames left to wait for an answer */
    uint8_t join_tries;
    /* connected */
    uint8_t pack_id;
    uint8_t slot;
    otc_ctrl_t ctrl;
    otc_aes_t session;  /* this join's key (crypto.h) */
    bool have_session;
    uint32_t session_frame; /* the last frame an uplink was sealed in: a nonce never goes back */
    uint16_t down_history; /* bit set: downlink lost, newest in bit 0 */
    uint8_t down_rssi_step;
    /* antennas: averaged beacon RSSI in 1/16 dB */
    int32_t ant_rssi_q4[2];
    uint8_t beacon_antenna;
    /* pairing */
    bool pairing;
    uint8_t pair_pub[OTC_PAIR_PUB_BYTES];
    uint16_t pair_net_id;  /* the network of the base found in pairing mode */
    char pair_name[OTC_NAME_MAX_BYTES + 1]; /* its name */
    bool pair_answered;
    otc_pack_link_stats_t stats;
    uint8_t tx[OTC_PKT_MAX_BYTES];
    uint8_t rx[OTC_PKT_MAX_BYTES]; /* a downlink, decrypted in place */
} otc_pack_link_t;

void otc_pack_link_init(otc_pack_link_t *l, const otc_pack_link_config_t *cfg,
                        const otc_pack_link_hooks_t *hooks);

/* The next radio operation. `now_us` is the local time; a scan starts from it. */
void otc_pack_link_next(otc_pack_link_t *l, uint32_t now_us, otc_radio_op_t *op);

/* The result of the operation last returned by otc_pack_link_next(). */
void otc_pack_link_done(otc_pack_link_t *l, const otc_radio_result_t *res);

/* Pairing mode with this X25519 public key, or back to normal (both start the search again).
 * In pairing mode there is no audio and no session. */
void otc_pack_link_pair_start(otc_pack_link_t *l, const uint8_t pub[OTC_PAIR_PUB_BYTES]);
void otc_pack_link_pair_stop(otc_pack_link_t *l);

/* Queue a control message to the base. False if the previous one is not acknowledged yet or
 * the pack is not connected. */
bool otc_pack_link_send_ctrl(otc_pack_link_t *l, uint8_t type, const uint8_t *payload, uint8_t len);

/* Downlinks missed in the last 16 frames, 0..15, as sent in the uplink. */
uint8_t otc_pack_link_loss(const otc_pack_link_t *l);

/* The antenna data is sent and received on. */
uint8_t otc_pack_link_antenna(const otc_pack_link_t *l);

#ifdef __cplusplus
}
#endif

#endif /* OTC_PACK_LINK_H */
