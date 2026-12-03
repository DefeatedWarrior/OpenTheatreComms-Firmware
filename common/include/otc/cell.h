/*
 * A base station's cell: the master side of the link.
 *
 * Every frame it sends the beacon, listens in the join slot (while a slot is free), listens
 * to each occupied uplink slot and sends each occupied downlink slot. It keeps the slot table:
 * a pack that joins gets a pack ID (the same one each time, by its permanent ID, while the
 * base runs) and a free slot; a pack not heard for drop_frames loses its slot. Join answers
 * ride in the next few beacons. Each slot has its own control-message channel.
 *
 * Pairing (pair.h): while open, the beacon says so and the join slot also takes pairing
 * hellos. A pack that says hello gets a slot as if it had joined, but that slot carries its
 * public key up and the base's answer down instead of audio, with no session key.
 *
 * Driven exactly like the pack's link (radio_op.h): otc_cell_next(), carry it out,
 * otc_cell_done(), repeat. The base's clock is the cell's reference: frame f starts at
 * start_us + 20000 * (f - first frame) in its own microseconds.
 *
 * No heap; everything lives in the otc_cell_t.
 */
#ifndef OTC_CELL_H
#define OTC_CELL_H

#include "otc/crypto.h"
#include "otc/ctrl.h"
#include "otc/protocol.h"
#include "otc/radio_op.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_CELL_MAX_IDS 64u   /* packs remembered by permanent ID */
#define OTC_CELL_ACK_QUEUE 4u  /* join answers waiting to go out */

typedef struct {
    uint16_t net_id;
    uint8_t cell_id;
    uint8_t key[OTC_KEY_BYTES];
    uint8_t n_channels;
    otc_layout_t layout;
    uint32_t sync_offset_us; /* as the packs' (sync.h) */
    uint32_t rx_guard_us;    /* receiver opens this early for an uplink or join request */
    uint32_t rx_window_us;   /* and waits this long past the expected sync word */
    uint32_t drop_frames;    /* uplinks missed in a row before a slot is freed */
    uint8_t ack_repeats;     /* beacons each join answer goes out in */
    bool server;             /* beacon flags */
    bool no_server;
} otc_cell_config_t;

otc_cell_config_t otc_cell_default_config(void);

typedef struct {
    void *ctx;
    /* An uplink arrived in `slot`. Pointers valid only during the call. */
    void (*on_uplink)(void *ctx, uint32_t frame, uint8_t slot, const otc_uplink_t *u, int16_t rssi_dbm);
    /* The uplink from the pack in `slot` did not arrive. */
    void (*on_uplink_lost)(void *ctx, uint32_t frame, uint8_t slot, uint8_t pack_id);
    /* Fill in the mix for `slot`: audio, call, caller, activity. The cell fills in the rest.
     * Pointers must stay valid until the next call into the cell. */
    void (*fill_downlink)(void *ctx, uint32_t frame, uint8_t slot, otc_downlink_t *d);
    /* A pack joined (or joined again) in `slot`. */
    void (*on_join)(void *ctx, uint8_t slot, uint8_t pack_id, const uint8_t uid[OTC_UID_BYTES]);
    /* The pack in `slot` was not heard for drop_frames and its slot is free. */
    void (*on_leave)(void *ctx, uint8_t slot, uint8_t pack_id);
    /* A new control message from the pack in `slot`. */
    void (*on_ctrl)(void *ctx, uint8_t slot, uint8_t pack_id, const otc_ctrl_block_t *b);
    /* A pack in a pairing slot sent its public key (once per pairing). Work out the answer
     * away from the radio (X25519 takes milliseconds) and give it with otc_cell_pair_answer().
     * May be NULL when pairing is never opened. */
    void (*on_pair_request)(void *ctx, uint8_t slot, uint8_t pack_id, const uint8_t uid[OTC_UID_BYTES],
                            const uint8_t pub[OTC_PAIR_PUB_BYTES]);
} otc_cell_hooks_t;

typedef struct {
    bool used;
    uint8_t pack_id;
    uint8_t uid[OTC_UID_BYTES];
    uint32_t missed;     /* uplinks missed in a row */
    uint16_t history;    /* bit set: uplink lost, newest in bit 0 */
    uint8_t rssi_step;
    otc_aes_t session; /* the key of the pack's latest join (crypto.h) */
    otc_ctrl_t ctrl;
    bool pairing;     /* a pairing slot: no audio, no session */
    bool pair_asked;  /* its public key has been passed on */
    bool has_answer;
    uint8_t answer[OTC_PAIR_ANSWER_LEN];
} otc_cell_slot_t;

typedef struct {
    uint32_t beacons;
    uint32_t joins_heard, joins_refused, joins_bad;
    uint32_t uplinks, uplinks_lost;
    uint32_t bad_tags; /* uplinks that failed their check (forged, or an old key) */
    uint32_t downlinks, skipped;
    uint32_t leaves;
    uint32_t pair_hellos, pair_requests;
} otc_cell_stats_t;

typedef enum {
    CELL_PHASE_BEACON = 0,
    CELL_PHASE_JOIN,
    CELL_PHASE_UP,
    CELL_PHASE_DOWN,
} otc_cell_phase_t;

typedef struct {
    otc_cell_config_t cfg;
    otc_cell_hooks_t hooks;
    uint32_t frame;
    uint32_t frame_start_us;
    otc_cell_phase_t phase;
    uint8_t index; /* slot being handled in the UP and DOWN phases */
    bool join_open;
    otc_cell_slot_t slots[OTC_MAX_SLOTS];
    struct {
        uint8_t uid[OTC_UID_BYTES];
        uint8_t pack_id;
    } ids[OTC_CELL_MAX_IDS];
    uint8_t n_ids;
    struct {
        uint8_t uid[OTC_UID_BYTES];
        uint8_t type; /* OTC_CTRL_JOIN_ACK or OTC_CTRL_PAIR_SLOT, both 12 bytes */
        uint8_t buf[OTC_JOIN_ACK_BYTES];
        uint8_t repeats;
    } acks[OTC_CELL_ACK_QUEUE];
    struct {
        bool open;
        uint32_t until; /* frame it closes at */
        uint8_t name[OTC_NAME_MAX_BYTES];
        uint8_t name_len;
    } pair;
    uint8_t ack_next;
    int8_t ack_sent; /* entry in the beacon being sent, or -1 */
    otc_cell_stats_t stats;
    uint8_t tx[OTC_PKT_MAX_BYTES];
    uint8_t rx[OTC_PKT_MAX_BYTES]; /* an uplink, decrypted in place */
} otc_cell_t;

/* `start_us`: the local time frame `first_frame` starts (give it a few milliseconds ahead). */
void otc_cell_init(otc_cell_t *c, const otc_cell_config_t *cfg, const otc_cell_hooks_t *hooks,
                   uint32_t start_us, uint32_t first_frame);

void otc_cell_next(otc_cell_t *c, otc_radio_op_t *op);
void otc_cell_done(otc_cell_t *c, const otc_radio_result_t *res);

/* Queue a control message to the pack with this ID. False if it has no slot or its previous
 * message is not acknowledged yet. */
bool otc_cell_send_ctrl(otc_cell_t *c, uint8_t pack_id, uint8_t type, const uint8_t *payload, uint8_t len);

/* Pairing mode for `frames` frames, the base's name in the beacon. Again to extend it. */
void otc_cell_pair_open(otc_cell_t *c, uint32_t frames, const char *name);
void otc_cell_pair_close(otc_cell_t *c);
bool otc_cell_pair_is_open(const otc_cell_t *c);
/* The answer to the pack in pairing slot `slot` (pair.h's otc_pair_answer_make). False if
 * that slot is no longer a pairing slot. */
bool otc_cell_pair_answer(otc_cell_t *c, uint8_t slot, const uint8_t answer[OTC_PAIR_ANSWER_LEN]);

/* The slot a pack is in, or -1. */
int otc_cell_slot_of(const otc_cell_t *c, uint8_t pack_id);

/* Uplinks missed in the last 16 frames for a slot, 0..15. */
uint8_t otc_cell_loss(const otc_cell_t *c, uint8_t slot);

#ifdef __cplusplus
}
#endif

#endif /* OTC_CELL_H */
