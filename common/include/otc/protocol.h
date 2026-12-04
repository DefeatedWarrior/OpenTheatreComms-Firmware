/*
 * OpenTheatreComms air protocol: packet formats shared by the beltpack, the base station,
 * the simulator and (mirrored in Go) the mixer server. See docs/PROTOCOL.md.
 *
 * Portable C11, no heap, no I/O. Multi-byte fields are little-endian on the wire.
 */
#ifndef OTC_PROTOCOL_H
#define OTC_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Protocol version. 0 means "still changing": packs refuse to join a base with another version. */
#define OTC_PROTO_VERSION 0

/* Audio framing. */
#define OTC_FRAME_US 20000u
#define OTC_SAMPLE_RATE_HZ 16000u
#define OTC_SAMPLES_PER_FRAME 320u

/* Limits. */
#define OTC_MAX_SLOTS 12u       /* uplink/downlink slot pairs per cell */
#define OTC_NUM_KEYS 4u         /* talk keys per pack */
#define OTC_PACK_ID_NONE 0u     /* pack IDs are 1..254 */
#define OTC_PACK_ID_MAX 254u
#define OTC_UID_BYTES 6u        /* a pack's permanent ID (its MAC address) */
#define OTC_KEY_BYTES 16u       /* shared network key */

/* Sizes. A slot is timed for the largest packet, so these are hard limits. On air an uplink
 * or downlink is at most OTC_PKT_MAX_BYTES: header, control block, audio and the 4-byte
 * authentication tag (crypto.h) together, so before sealing it is at most OTC_PKT_PLAIN_MAX.
 * Audio alone fills it; a control block that does not fit beside a frame's audio replaces
 * that frame's audio (the codec's loss recovery covers it). 72 bytes take 342 us on air
 * (otc_airtime_us). Beacons carry the tag too. */
#define OTC_HDR_BYTES 8u
#define OTC_TAG_BYTES 4u
#define OTC_PKT_MAX_BYTES 72u
#define OTC_PKT_PLAIN_MAX (OTC_PKT_MAX_BYTES - OTC_TAG_BYTES)
#define OTC_AUDIO_MAX_BYTES (OTC_PKT_PLAIN_MAX - OTC_HDR_BYTES) /* one Opus frame: 24 kb/s is 60 */
#define OTC_CTRL_MAX_BYTES 24u  /* control block on the wire: length, type, payload */
#define OTC_CTRL_PAYLOAD_MAX (OTC_CTRL_MAX_BYTES - 2u)
#define OTC_BEACON_FIXED_BYTES 15u
#define OTC_BEACON_MAX_BYTES (OTC_BEACON_FIXED_BYTES + OTC_MAX_SLOTS + OTC_CTRL_MAX_BYTES)
#define OTC_JOIN_REQ_BYTES 18u
#define OTC_PAIR_HELLO_BYTES 14u

/* The air: FLRC at 2.6 Mb/s with 3/4 coding (otc_radio's settings). A packet is a 16-bit
 * preamble, 21 bits of the radio's own, a 32-bit sync word, then a 16-bit length header, the
 * payload, a 16-bit CRC and a 6-bit tail, all coded at 3/4. This is the LR20xx driver's
 * time-on-air formula, which the radio's own sums match: 16 bytes 112 us, 72 bytes 342 us. */
#define OTC_AIR_KBPS 2600u
#define OTC_AIR_UNCODED_BITS (16u + 21u + 32u)
#define OTC_AIR_CODED_EXTRA_BITS (16u + 16u + 6u)
#define OTC_AIR_SYNC_US 19u /* from the start of a packet to the end of its sync word: 48 bits */
static inline uint32_t otc_airtime_us(uint32_t len)
{
    uint32_t coded = (12u * (len * 8u + OTC_AIR_CODED_EXTRA_BITS) + 8u) / 9u; /* ceil(x / (3/4)) */
    uint32_t bits = OTC_AIR_UNCODED_BITS + coded;
    return (bits * 1000u + OTC_AIR_KBPS - 1u) / OTC_AIR_KBPS;
}

/* Packet type: the high four bits of the first byte. The low four bits are per-type flags. */
typedef enum {
    OTC_PKT_INVALID = 0,
    OTC_PKT_BEACON = 1,
    OTC_PKT_JOIN_REQ = 2,
    OTC_PKT_PAIR_HELLO = 3, /* join slot: a pack in pairing mode asks a base in pairing mode */
    OTC_PKT_UPLINK = 4,
    OTC_PKT_DOWNLINK = 5,
    OTC_PKT_PAIR_UP = 6,    /* uplink slot given for pairing: the pack's public key */
    OTC_PKT_PAIR_DOWN = 7,  /* downlink slot given for pairing: the base's answer, once ready */
} otc_pkt_type_t;

/* Control message types. Payload formats are in docs/PROTOCOL.md. */
typedef enum {
    OTC_CTRL_JOIN_ACK = 0x01, /* beacon only: a pack's ID and slot */
    OTC_CTRL_JOIN_NAK = 0x02, /* beacon only: join refused */
    OTC_CTRL_PAIR_OPEN = 0x03, /* beacon only: this base is in pairing mode; payload its name */
    OTC_CTRL_PAIR_SLOT = 0x04, /* beacon only: a slot for a pack's pairing */
    OTC_CTRL_KEY_PROFILE = 0x10,
    OTC_CTRL_LEVELS = 0x11,
    OTC_CTRL_NAME = 0x12,
    OTC_CTRL_CONFIG = 0x13,
    OTC_CTRL_TALK_OFF = 0x14, /* to pack: close these talk keys */
    OTC_CTRL_TALKERS = 0x15,  /* to pack: who is talking on each key's channel */
} otc_ctrl_type_t;

#define OTC_NAME_MAX_BYTES 12 /* a pack's name in a NAME message */

/* Key profile: what each talk key does, the payload of a KEY_PROFILE message. The server's
 * Config datagram carries the same bytes, so a base passes them on as they come. One byte
 * per key, key 1 first: the channel (0..15) in bits 0-3, talks on it (bit 4), listens to it
 * (bit 5); bits 6-7 are zero. A key that neither talks nor listens has no channel. */
#define OTC_KEY_PROFILE_BYTES OTC_NUM_KEYS
#define OTC_KEY_PROFILE_CHANNEL 0x0fu
#define OTC_KEY_PROFILE_TALK 0x10u
#define OTC_KEY_PROFILE_LISTEN 0x20u
#define OTC_CHANNELS 16u
typedef struct {
    uint8_t channel; /* 0..15, shown as 1..16 */
    bool talk;
    bool listen;
} otc_key_profile_t;

/* A control block: on the wire it is [length][type][payload], where length counts type + payload. */
typedef struct {
    uint8_t type;
    uint8_t len; /* payload bytes, 0..OTC_CTRL_PAYLOAD_MAX */
    const uint8_t *data;
} otc_ctrl_block_t;

/* Frame layout, carried in every beacon so packs need no compiled-in timing. Microseconds,
 * each a multiple of 20 and at most 5100. */
typedef struct {
    uint16_t beacon_us;
    uint16_t join_us;
    uint16_t up_us;   /* one uplink slot */
    uint16_t gap_us;  /* mix gap between the last uplink and the first downlink */
    uint16_t down_us; /* one downlink slot */
    uint8_t n_slots;  /* 1..OTC_MAX_SLOTS */
} otc_layout_t;

/* Uplink: pack to base, once per frame, whether or not the pack is talking. */
typedef struct {
    uint8_t pack_id;
    uint16_t seq;        /* low 16 bits of the frame counter the audio belongs to */
    uint8_t key_mask;    /* bit n: talk key n+1 is open. Resent every frame */
    uint8_t call_mask;   /* bit n: calling on key n+1 */
    bool reply;          /* talking to the last caller (Function button) */
    uint8_t battery_pct; /* 0..100 */
    bool charging;
    uint8_t loss;        /* downlinks missed in the last 16 frames, 0..15 */
    uint8_t rssi_step;   /* downlink RSSI, see otc_rssi_to_step() */
    uint8_t ctrl_seq;    /* control ARQ, see ctrl.h */
    uint8_t ctrl_ack;
    bool has_ctrl;
    otc_ctrl_block_t ctrl;
    const uint8_t *audio; /* one Opus frame, or NULL */
    uint8_t audio_len;    /* 0: no audio this frame */
} otc_uplink_t;

/* Downlink: base to one pack, once per frame, carrying that pack's personal mix. */
typedef struct {
    uint8_t pack_id;
    uint16_t seq;
    bool call;         /* someone is calling this pack */
    uint8_t caller_id; /* who, or OTC_PACK_ID_NONE */
    uint8_t call_keys; /* bit n: flash key n+1 */
    uint8_t activity;  /* bit n: someone is talking on the channel behind key n+1 */
    uint8_t loss;      /* the base's view of this pack's uplink, same units as the uplink */
    uint8_t rssi_step;
    uint8_t ctrl_seq;
    uint8_t ctrl_ack;
    bool has_ctrl;
    otc_ctrl_block_t ctrl;
    const uint8_t *audio;
    uint8_t audio_len; /* 0: silence */
} otc_downlink_t;

/* Beacon: base to everyone, first thing in every frame. */
typedef struct {
    bool join_open; /* the join slot may be used this frame */
    bool server;    /* a mixer server is mixing (false: the base mixes by itself) */
    bool no_server; /* networked mode, but the server has gone quiet */
    uint8_t version;
    uint16_t net_id;
    uint8_t cell_id;
    uint32_t frame; /* frame counter: drives hopping and sequence numbers */
    otc_layout_t layout;
    uint8_t slot_pack[OTC_MAX_SLOTS]; /* pack ID in each slot, OTC_PACK_ID_NONE if free */
    bool has_ctrl;
    otc_ctrl_block_t ctrl; /* broadcast control, for example a join answer */
} otc_beacon_t;

/* Join request: a pack that knows the network key asks for a slot, in the join slot. */
typedef struct {
    uint8_t version;
    uint16_t net_id;
    uint8_t uid[OTC_UID_BYTES];
    uint32_t nonce; /* fresh random number per attempt */
    uint32_t tag;   /* filled in by encode, checked by verify */
} otc_join_req_t;

/* Join answer: the payload of an OTC_CTRL_JOIN_ACK control block in a beacon. */
#define OTC_JOIN_ACK_BYTES 12u
typedef struct {
    uint8_t uid[OTC_UID_BYTES];
    uint8_t pack_id;
    uint8_t slot;
    uint32_t tag;
} otc_join_ack_t;

/* Pairing (pair.h, docs/PROTOCOL.md "Pairing"). None of these carry a tag: the pack has no
 * key yet. What protects pairing is the code both screens show. */
typedef struct {
    uint8_t version;
    uint16_t net_id; /* the network of the base being asked, from its beacon */
    uint8_t uid[OTC_UID_BYTES];
    uint32_t nonce; /* fresh per attempt; the base's slot answer repeats it */
} otc_pair_hello_t;

#define OTC_PAIR_SLOT_BYTES 12u
typedef struct {
    uint8_t uid[OTC_UID_BYTES];
    uint32_t nonce;
    uint8_t pack_id;
    uint8_t slot;
} otc_pair_slot_t;

#define OTC_PAIR_PUB_BYTES 32u
#define OTC_PAIR_UP_BYTES (4u + OTC_PAIR_PUB_BYTES)
typedef struct {
    uint8_t pack_id;
    uint16_t seq;
    uint8_t pub[OTC_PAIR_PUB_BYTES]; /* the pack's X25519 public key */
} otc_pair_up_t;

#define OTC_PAIR_ANSWER_LEN 56u /* OTC_PAIR_ANSWER_BYTES in pair.h */
#define OTC_PAIR_DOWN_MAX_BYTES (4u + OTC_PAIR_ANSWER_LEN)
typedef struct {
    uint8_t pack_id;
    uint16_t seq;
    bool has_answer; /* false: still working it out */
    uint8_t answer[OTC_PAIR_ANSWER_LEN]; /* base public key, sealed network key, tag */
} otc_pair_down_t;

/* Type of a received packet, or OTC_PKT_INVALID. */
otc_pkt_type_t otc_pkt_type(const uint8_t *buf, size_t len);

/* Encoders return the number of bytes written, or 0 if the fields are out of range or the
 * buffer is too small. Decoders return false for anything malformed; pointers in the decoded
 * struct point into the input buffer. */
size_t otc_uplink_encode(uint8_t *out, size_t cap, const otc_uplink_t *u);
bool otc_uplink_decode(otc_uplink_t *u, const uint8_t *in, size_t len);

size_t otc_downlink_encode(uint8_t *out, size_t cap, const otc_downlink_t *d);
bool otc_downlink_decode(otc_downlink_t *d, const uint8_t *in, size_t len);

size_t otc_beacon_encode(uint8_t *out, size_t cap, const otc_beacon_t *b);
bool otc_beacon_decode(otc_beacon_t *b, const uint8_t *in, size_t len);

/* The tag binds the request to the network key and to the frame it is sent in, so a recorded
 * request cannot be replayed later. */
size_t otc_join_req_encode(uint8_t *out, size_t cap, const otc_join_req_t *r,
                           const uint8_t key[OTC_KEY_BYTES], uint32_t frame);
bool otc_join_req_decode(otc_join_req_t *r, const uint8_t *in, size_t len);
bool otc_join_req_verify(const uint8_t *in, size_t len, const uint8_t key[OTC_KEY_BYTES],
                         uint32_t frame);

/* The answer's tag covers the request's nonce, so a pack only accepts an answer to its own
 * latest request. */
size_t otc_join_ack_encode(uint8_t *out, size_t cap, const otc_join_ack_t *a,
                           const uint8_t key[OTC_KEY_BYTES], uint32_t nonce);
bool otc_join_ack_decode(otc_join_ack_t *a, const uint8_t *in, size_t len);
bool otc_join_ack_verify(const uint8_t *in, size_t len, const uint8_t key[OTC_KEY_BYTES],
                         uint32_t nonce);

/* Key profiles. Until it is given one, a pack uses the default: key n talks and listens on
 * channel n-1. Encode refuses a channel over 15; decode refuses any length but
 * OTC_KEY_PROFILE_BYTES, and bits 6-7 set. */
void otc_key_profile_default(otc_key_profile_t keys[OTC_NUM_KEYS]);
size_t otc_key_profile_encode(uint8_t *out, size_t cap, const otc_key_profile_t keys[OTC_NUM_KEYS]);
bool otc_key_profile_decode(otc_key_profile_t keys[OTC_NUM_KEYS], const uint8_t *in, size_t len);

size_t otc_pair_hello_encode(uint8_t *out, size_t cap, const otc_pair_hello_t *h);
bool otc_pair_hello_decode(otc_pair_hello_t *h, const uint8_t *in, size_t len);
size_t otc_pair_slot_encode(uint8_t *out, size_t cap, const otc_pair_slot_t *s);
bool otc_pair_slot_decode(otc_pair_slot_t *s, const uint8_t *in, size_t len);
size_t otc_pair_up_encode(uint8_t *out, size_t cap, const otc_pair_up_t *u);
bool otc_pair_up_decode(otc_pair_up_t *u, const uint8_t *in, size_t len);
size_t otc_pair_down_encode(uint8_t *out, size_t cap, const otc_pair_down_t *d);
bool otc_pair_down_decode(otc_pair_down_t *d, const uint8_t *in, size_t len);

/* Link quality: RSSI in 5 dB steps. Step 0 is -110 dBm or weaker, step 15 is -35 dBm or stronger. */
uint8_t otc_rssi_to_step(int rssi_dbm);
int otc_step_to_rssi(uint8_t step);

#ifdef __cplusplus
}
#endif

#endif /* OTC_PROTOCOL_H */
