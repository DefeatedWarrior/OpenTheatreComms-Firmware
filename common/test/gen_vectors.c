/*
 * Writes the protocol test vectors: one line per case, giving the field values and the exact
 * bytes the C code produces for them. The Go server's tests read the same file, so the two
 * implementations cannot drift apart unnoticed.
 *
 *   gen_vectors <file>           write the vectors
 *   gen_vectors --check <file>   fail if the file is not what this code produces
 *
 * After changing the protocol on purpose, run tools/update_vectors.sh and commit the result.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "otc/crypto.h"
#include "otc/frame.h"
#include "otc/hop.h"
#include "otc/mac.h"
#include "otc/pair.h"
#include "otc/protocol.h"

static unsigned rng = 20261112u;

static unsigned rnd(unsigned n)
{
    rng = rng * 1664525u + 1013904223u;
    return (rng >> 8) % n;
}

/* 32 random bits. (Two rnd() calls in one expression would be evaluated in whatever order
 * the compiler likes, and the vectors must be the same everywhere.) */
static uint32_t rnd32(void)
{
    uint32_t hi = rnd(65536);
    uint32_t lo = rnd(65536);
    return (hi << 16) | lo;
}

static void fill(uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        p[i] = (uint8_t)rnd(256);
    }
}

static void hex(FILE *out, const char *key, const uint8_t *p, size_t n)
{
    fprintf(out, " %s=", key);
    if (n == 0) {
        fputc('-', out);
    }
    for (size_t i = 0; i < n; i++) {
        fprintf(out, "%02x", p[i]);
    }
}

static void gen_uplinks(FILE *out)
{
    for (int i = 0; i < 40; i++) {
        uint8_t ctrl[OTC_CTRL_PAYLOAD_MAX], audio[OTC_AUDIO_MAX_BYTES], buf[OTC_PKT_PLAIN_MAX];
        otc_uplink_t u = {0};
        u.pack_id = (uint8_t)(1 + rnd(OTC_PACK_ID_MAX));
        u.seq = (uint16_t)rnd(65536);
        u.key_mask = (uint8_t)rnd(16);
        u.call_mask = (uint8_t)rnd(16);
        u.reply = rnd(2);
        u.battery_pct = (uint8_t)rnd(101);
        u.charging = rnd(2);
        u.loss = (uint8_t)rnd(16);
        u.rssi_step = (uint8_t)rnd(16);
        u.ctrl_seq = (uint8_t)rnd(16);
        u.ctrl_ack = (uint8_t)rnd(16);
        u.has_ctrl = rnd(3) == 0;
        u.ctrl.type = (uint8_t)rnd(256);
        u.ctrl.len = u.has_ctrl ? (uint8_t)rnd(OTC_CTRL_PAYLOAD_MAX + 1) : 0;
        u.ctrl.data = ctrl;
        u.audio_len = rnd(4) == 0 ? 0 : (uint8_t)(1 + rnd(OTC_AUDIO_MAX_BYTES));
        u.audio = audio;
        fill(ctrl, u.ctrl.len);
        fill(audio, u.audio_len);
        size_t n = otc_uplink_encode(buf, sizeof buf, &u);
        fprintf(out, "uplink pack_id=%u seq=%u key_mask=%u call_mask=%u reply=%d battery=%u charging=%d "
                "loss=%u rssi=%u ctrl_seq=%u ctrl_ack=%u has_ctrl=%d ctrl_type=%u",
                u.pack_id, u.seq, u.key_mask, u.call_mask, u.reply, u.battery_pct, u.charging, u.loss,
                u.rssi_step, u.ctrl_seq, u.ctrl_ack, u.has_ctrl, u.has_ctrl ? u.ctrl.type : 0);
        hex(out, "ctrl", ctrl, u.ctrl.len);
        hex(out, "audio", audio, u.audio_len);
        hex(out, "bytes", buf, n);
        fputc('\n', out);
    }
}

static void gen_downlinks(FILE *out)
{
    for (int i = 0; i < 40; i++) {
        uint8_t ctrl[OTC_CTRL_PAYLOAD_MAX], audio[OTC_AUDIO_MAX_BYTES], buf[OTC_PKT_PLAIN_MAX];
        otc_downlink_t d = {0};
        d.pack_id = (uint8_t)(1 + rnd(OTC_PACK_ID_MAX));
        d.seq = (uint16_t)rnd(65536);
        d.call = rnd(2);
        d.caller_id = (uint8_t)rnd(OTC_PACK_ID_MAX + 1);
        d.call_keys = (uint8_t)rnd(16);
        d.activity = (uint8_t)rnd(16);
        d.loss = (uint8_t)rnd(16);
        d.rssi_step = (uint8_t)rnd(16);
        d.ctrl_seq = (uint8_t)rnd(16);
        d.ctrl_ack = (uint8_t)rnd(16);
        d.has_ctrl = rnd(3) == 0;
        d.ctrl.type = (uint8_t)rnd(256);
        d.ctrl.len = d.has_ctrl ? (uint8_t)rnd(OTC_CTRL_PAYLOAD_MAX + 1) : 0;
        d.ctrl.data = ctrl;
        d.audio_len = rnd(4) == 0 ? 0 : (uint8_t)(1 + rnd(OTC_AUDIO_MAX_BYTES));
        d.audio = audio;
        fill(ctrl, d.ctrl.len);
        fill(audio, d.audio_len);
        size_t n = otc_downlink_encode(buf, sizeof buf, &d);
        fprintf(out, "downlink pack_id=%u seq=%u call=%d caller=%u call_keys=%u activity=%u loss=%u rssi=%u "
                "ctrl_seq=%u ctrl_ack=%u has_ctrl=%d ctrl_type=%u",
                d.pack_id, d.seq, d.call, d.caller_id, d.call_keys, d.activity, d.loss, d.rssi_step,
                d.ctrl_seq, d.ctrl_ack, d.has_ctrl, d.has_ctrl ? d.ctrl.type : 0);
        hex(out, "ctrl", ctrl, d.ctrl.len);
        hex(out, "audio", audio, d.audio_len);
        hex(out, "bytes", buf, n);
        fputc('\n', out);
    }
}

static void gen_beacons(FILE *out)
{
    for (int i = 0; i < 20; i++) {
        uint8_t ctrl[OTC_CTRL_PAYLOAD_MAX], buf[OTC_BEACON_MAX_BYTES];
        otc_beacon_t b = {0};
        b.join_open = rnd(2);
        b.version = (uint8_t)rnd(4);
        b.net_id = (uint16_t)rnd(65536);
        b.cell_id = (uint8_t)rnd(256);
        b.frame = rnd32();
        b.has_ctrl = rnd(3) == 0;
        unsigned mode = rnd(3); /* a server mixing, a server missing, or neither (standalone) */
        b.server = mode == 1;
        b.no_server = mode == 2;
        b.layout.n_slots = (uint8_t)(1 + rnd(OTC_MAX_SLOTS));
        b.layout.beacon_us = (uint16_t)(20 * (10 + rnd(30)));
        b.layout.join_us = (uint16_t)(20 * (20 + rnd(30)));
        b.layout.up_us = (uint16_t)(20 * (30 + rnd(8)));
        b.layout.gap_us = (uint16_t)(20 * (25 + rnd(100)));
        b.layout.down_us = (uint16_t)(20 * (30 + rnd(8)));
        for (unsigned s = 0; s < b.layout.n_slots; s++) {
            b.slot_pack[s] = (uint8_t)rnd(OTC_PACK_ID_MAX + 1);
        }
        b.ctrl.type = (uint8_t)rnd(256);
        b.ctrl.len = b.has_ctrl ? (uint8_t)rnd(OTC_CTRL_PAYLOAD_MAX + 1) : 0;
        b.ctrl.data = ctrl;
        fill(ctrl, b.ctrl.len);
        size_t n = otc_beacon_encode(buf, sizeof buf, &b);
        fprintf(out, "beacon join_open=%d server=%d no_server=%d version=%u net_id=%u cell_id=%u frame=%lu "
                "beacon_us=%u join_us=%u up_us=%u gap_us=%u down_us=%u n_slots=%u has_ctrl=%d ctrl_type=%u",
                b.join_open, b.server, b.no_server, b.version, b.net_id, b.cell_id, (unsigned long)b.frame,
                b.layout.beacon_us, b.layout.join_us, b.layout.up_us, b.layout.gap_us, b.layout.down_us,
                b.layout.n_slots, b.has_ctrl, b.has_ctrl ? b.ctrl.type : 0);
        hex(out, "slots", b.slot_pack, b.layout.n_slots);
        hex(out, "ctrl", ctrl, b.ctrl.len);
        hex(out, "bytes", buf, n); /* "-" if the layout does not fit in a frame */
        fprintf(out, " valid=%d total_us=%lu last_up_us=%lu last_down_us=%lu max_slots=%u\n",
                otc_layout_valid(&b.layout), (unsigned long)otc_layout_total_us(&b.layout),
                (unsigned long)otc_layout_up_start_us(&b.layout, (uint8_t)(b.layout.n_slots - 1)),
                (unsigned long)otc_layout_down_start_us(&b.layout, (uint8_t)(b.layout.n_slots - 1)),
                otc_layout_max_slots(&b.layout));
    }
}

static void gen_joins(FILE *out)
{
    for (int i = 0; i < 10; i++) {
        uint8_t key[OTC_KEY_BYTES], buf[OTC_JOIN_REQ_BYTES], abuf[OTC_JOIN_ACK_BYTES];
        otc_join_req_t r = {0};
        r.version = (uint8_t)rnd(4);
        r.net_id = (uint16_t)rnd(65536);
        r.nonce = rnd32();
        uint32_t frame = rnd32();
        fill(key, sizeof key);
        fill(r.uid, sizeof r.uid);
        otc_join_req_encode(buf, sizeof buf, &r, key, frame);
        fprintf(out, "joinreq version=%u net_id=%u nonce=%lu frame=%lu", r.version, r.net_id,
                (unsigned long)r.nonce, (unsigned long)frame);
        hex(out, "uid", r.uid, sizeof r.uid);
        hex(out, "key", key, sizeof key);
        hex(out, "bytes", buf, sizeof buf);
        fputc('\n', out);

        otc_join_ack_t a = {0};
        a.pack_id = (uint8_t)(1 + rnd(OTC_PACK_ID_MAX));
        a.slot = (uint8_t)rnd(OTC_MAX_SLOTS);
        memcpy(a.uid, r.uid, sizeof a.uid);
        otc_join_ack_encode(abuf, sizeof abuf, &a, key, r.nonce);
        fprintf(out, "joinack pack_id=%u slot=%u nonce=%lu", a.pack_id, a.slot, (unsigned long)r.nonce);
        hex(out, "uid", a.uid, sizeof a.uid);
        hex(out, "key", key, sizeof key);
        hex(out, "bytes", abuf, sizeof abuf);
        fputc('\n', out);
    }
}

static void gen_misc(FILE *out)
{
    static const uint8_t counts[] = {1, 2, 3, 7, 8, 16};
    for (unsigned c = 0; c < sizeof counts; c++) {
        for (int k = 0; k < 3; k++) {
            uint32_t seed = rnd32();
            uint32_t first = k == 0 ? 0 : rnd32();
            uint8_t ch[48];
            for (uint32_t f = 0; f < sizeof ch; f++) {
                ch[f] = otc_hop_channel(seed, first + f, counts[c]);
            }
            fprintf(out, "hop seed=%lu n=%u first_frame=%lu", (unsigned long)seed, counts[c], (unsigned long)first);
            hex(out, "channels", ch, sizeof ch);
            fputc('\n', out);
        }
    }
    for (int len = 0; len <= 40; len += (len < 18 ? 1 : 11)) {
        uint8_t key[16], msg[40];
        fill(key, sizeof key);
        fill(msg, (size_t)len);
        fprintf(out, "siphash");
        hex(out, "key", key, sizeof key);
        hex(out, "msg", msg, (size_t)len);
        fprintf(out, " hash=%016llx\n", (unsigned long long)otc_siphash24(key, msg, (size_t)len));
    }
    for (int dbm = -130; dbm <= 0; dbm += 7) {
        fprintf(out, "rssi dbm=%d step=%u back=%d\n", dbm, otc_rssi_to_step(dbm),
                otc_step_to_rssi(otc_rssi_to_step(dbm)));
    }
}

/* Packet protection: session keys, sealed packets of every length, sealed beacons. */
static void gen_crypto(FILE *out)
{
    for (int i = 0; i < 6; i++) {
        uint8_t net[OTC_KEY_BYTES], uid[OTC_UID_BYTES], key[OTC_KEY_BYTES];
        fill(net, sizeof net);
        fill(uid, sizeof uid);
        uint32_t nonce = rnd32(), frame = rnd32();
        uint8_t pack_id = (uint8_t)(1 + rnd(OTC_PACK_ID_MAX));
        otc_session_key(net, uid, nonce, frame, pack_id, key);
        fprintf(out, "session nonce=%lu frame=%lu pack_id=%u", (unsigned long)nonce, (unsigned long)frame, pack_id);
        hex(out, "net", net, sizeof net);
        hex(out, "uid", uid, sizeof uid);
        hex(out, "key", key, sizeof key);
        fputc('\n', out);
    }
    for (unsigned len = OTC_HDR_BYTES; len <= OTC_PKT_PLAIN_MAX; len += 3) {
        uint8_t key[OTC_KEY_BYTES], plain[OTC_PKT_MAX_BYTES], buf[OTC_PKT_MAX_BYTES];
        fill(key, sizeof key);
        fill(plain, len);
        otc_pkt_ctx_t ctx = {.dir = (otc_dir_t)rnd(2), .pack_id = (uint8_t)rnd(256), .frame = rnd32(),
                             .net_id = (uint16_t)rnd(65536), .cell_id = (uint8_t)rnd(256)};
        otc_aes_t a;
        otc_aes_init(&a, key);
        memcpy(buf, plain, len);
        size_t n = otc_pkt_seal(buf, len, sizeof buf, &a, &ctx);
        fprintf(out, "seal dir=%u pack_id=%u frame=%lu net_id=%u cell_id=%u", (unsigned)ctx.dir, ctx.pack_id,
                (unsigned long)ctx.frame, ctx.net_id, ctx.cell_id);
        hex(out, "key", key, sizeof key);
        hex(out, "plain", plain, len);
        hex(out, "bytes", buf, n);
        fputc('\n', out);
    }
    for (int i = 0; i < 6; i++) {
        uint8_t key[OTC_KEY_BYTES], buf[OTC_PKT_MAX_BYTES];
        size_t len = OTC_BEACON_FIXED_BYTES + rnd(OTC_MAX_SLOTS + OTC_CTRL_MAX_BYTES + 1);
        fill(key, sizeof key);
        fill(buf, len);
        fputs("bcnseal", out);
        hex(out, "key", key, sizeof key);
        hex(out, "plain", buf, len);
        size_t n = otc_beacon_seal(buf, len, sizeof buf, key);
        hex(out, "bytes", buf, n);
        fputc('\n', out);
    }
}

/* Appended at the end, so the earlier lines (and their random numbers) stay as they were. */
static void gen_pairing(FILE *out)
{
    for (int i = 0; i < 4; i++) {
        uint8_t data[150], h[32];
        size_t n = rnd(sizeof data);
        fill(data, n);
        otc_sha256(data, n, h);
        fputs("sha256", out);
        hex(out, "data", data, n);
        hex(out, "hash", h, sizeof h);
        fputc('\n', out);
    }
    for (int i = 0; i < 4; i++) {
        uint8_t base_priv[32], pack_priv[32], base_pub[32], pack_pub[32], shared[32], key[16], net[16], uid[6];
        uint8_t answer[OTC_PAIR_ANSWER_BYTES];
        uint16_t code = 0;
        fill(base_priv, 32);
        fill(pack_priv, 32);
        fill(net, sizeof net);
        fill(uid, sizeof uid);
        uint16_t net_id = (uint16_t)rnd(65536);
        otc_x25519_public(base_pub, base_priv);
        otc_x25519_public(pack_pub, pack_priv);
        otc_x25519(shared, base_priv, pack_pub);
        otc_pair_derive(shared, base_pub, pack_pub, key, &code);
        otc_pair_answer_make(answer, base_pub, key, net, net_id, uid);
        fprintf(out, "pairing code=%u net_id=%u", code, net_id);
        hex(out, "base_priv", base_priv, 32);
        hex(out, "pack_priv", pack_priv, 32);
        hex(out, "base_pub", base_pub, 32);
        hex(out, "pack_pub", pack_pub, 32);
        hex(out, "shared", shared, 32);
        hex(out, "pair_key", key, sizeof key);
        hex(out, "net_key", net, sizeof net);
        hex(out, "uid", uid, sizeof uid);
        hex(out, "answer", answer, sizeof answer);
        fputc('\n', out);
    }
    for (int i = 0; i < 4; i++) {
        uint8_t buf[OTC_PKT_MAX_BYTES];
        otc_pair_hello_t hl = {.version = (uint8_t)rnd(4), .net_id = (uint16_t)rnd(65536), .nonce = rnd32()};
        fill(hl.uid, sizeof hl.uid);
        size_t n = otc_pair_hello_encode(buf, sizeof buf, &hl);
        fprintf(out, "pairhello version=%u net_id=%u nonce=%lu", hl.version, hl.net_id, (unsigned long)hl.nonce);
        hex(out, "uid", hl.uid, sizeof hl.uid);
        hex(out, "bytes", buf, n);
        fputc('\n', out);

        otc_pair_slot_t sl = {.nonce = hl.nonce, .pack_id = (uint8_t)(1 + rnd(OTC_PACK_ID_MAX)),
                              .slot = (uint8_t)rnd(OTC_MAX_SLOTS)};
        memcpy(sl.uid, hl.uid, sizeof sl.uid);
        n = otc_pair_slot_encode(buf, sizeof buf, &sl);
        fprintf(out, "pairslot nonce=%lu pack_id=%u slot=%u", (unsigned long)sl.nonce, sl.pack_id, sl.slot);
        hex(out, "uid", sl.uid, sizeof sl.uid);
        hex(out, "bytes", buf, n);
        fputc('\n', out);

        otc_pair_up_t up = {.pack_id = sl.pack_id, .seq = (uint16_t)rnd(65536)};
        fill(up.pub, sizeof up.pub);
        n = otc_pair_up_encode(buf, sizeof buf, &up);
        fprintf(out, "pairup pack_id=%u seq=%u", up.pack_id, up.seq);
        hex(out, "pub", up.pub, sizeof up.pub);
        hex(out, "bytes", buf, n);
        fputc('\n', out);

        otc_pair_down_t dn = {.pack_id = sl.pack_id, .seq = (uint16_t)rnd(65536), .has_answer = i % 2 == 1};
        if (dn.has_answer) {
            fill(dn.answer, sizeof dn.answer);
        }
        n = otc_pair_down_encode(buf, sizeof buf, &dn);
        fprintf(out, "pairdown pack_id=%u seq=%u", dn.pack_id, dn.seq);
        hex(out, "answer", dn.answer, dn.has_answer ? sizeof dn.answer : 0u);
        hex(out, "bytes", buf, n);
        fputc('\n', out);
    }
}

/* Key profiles, then byte strings that must be refused (bytes, with no fields). Last, so the
 * vectors before them stay as they were. */
static void gen_key_profiles(FILE *out)
{
    for (int i = 0; i < 16; i++) {
        otc_key_profile_t keys[OTC_NUM_KEYS];
        uint8_t channels[OTC_NUM_KEYS], buf[OTC_KEY_PROFILE_BYTES];
        unsigned talk = 0, listen = 0;
        for (unsigned k = 0; k < OTC_NUM_KEYS; k++) {
            keys[k].channel = channels[k] = (uint8_t)rnd(OTC_CHANNELS);
            keys[k].talk = rnd(4) != 0;
            keys[k].listen = rnd(4) != 0;
            talk |= keys[k].talk ? 1u << k : 0u;
            listen |= keys[k].listen ? 1u << k : 0u;
        }
        otc_key_profile_encode(buf, sizeof buf, keys);
        fprintf(out, "keyprofile talk=%u listen=%u", talk, listen);
        hex(out, "channels", channels, sizeof channels);
        hex(out, "bytes", buf, sizeof buf);
        fputc('\n', out);
    }
    for (int i = 0; i < 8; i++) {
        uint8_t buf[OTC_KEY_PROFILE_BYTES + 1];
        size_t n = OTC_KEY_PROFILE_BYTES;
        fill(buf, sizeof buf);
        for (size_t k = 0; k < sizeof buf; k++) {
            buf[k] &= 0x3fu;
        }
        if (i % 3 == 0) {
            n = (size_t)rnd(OTC_KEY_PROFILE_BYTES + 2); /* any length but the right one */
            n = n == OTC_KEY_PROFILE_BYTES ? n + 1 : n;
        } else {
            unsigned k = rnd(OTC_KEY_PROFILE_BYTES);
            buf[k] |= (uint8_t)(0x40u << rnd(2)); /* a bit that must be 0 */
        }
        otc_key_profile_t keys[OTC_NUM_KEYS];
        if (otc_key_profile_decode(keys, buf, n)) {
            continue; /* cannot happen; the C test would fail first */
        }
        fprintf(out, "keyprofilebad");
        hex(out, "bytes", buf, n);
        fputc('\n', out);
    }
}

static void generate(FILE *out)
{
    fprintf(out, "# OpenTheatreComms protocol test vectors. Generated by common/test/gen_vectors.c.\n"
                 "# Do not edit: run tools/update_vectors.sh. Read by the C and Go tests.\n");
    gen_uplinks(out);
    gen_downlinks(out);
    gen_beacons(out);
    gen_joins(out);
    gen_misc(out);
    gen_crypto(out);
    gen_pairing(out);
    gen_key_profiles(out);
}

int main(int argc, char **argv)
{
    bool check = argc == 3 && strcmp(argv[1], "--check") == 0;
    if (argc != 2 && !check) {
        fprintf(stderr, "usage: gen_vectors [--check] <file>\n");
        return 2;
    }
    const char *path = argv[argc - 1];
    if (!check) {
        FILE *out = fopen(path, "w");
        if (out == NULL) {
            perror(path);
            return 1;
        }
        generate(out);
        return fclose(out) == 0 ? 0 : 1;
    }
    FILE *fresh = tmpfile(), *saved = fopen(path, "r");
    if (fresh == NULL || saved == NULL) {
        fprintf(stderr, "%s: cannot open (run tools/update_vectors.sh)\n", path);
        return 1;
    }
    generate(fresh);
    rewind(fresh);
    char a[2048], b[2048];
    for (int line = 1;; line++) {
        char *ra = fgets(a, sizeof a, fresh), *rb = fgets(b, sizeof b, saved);
        if (ra == NULL && rb == NULL) {
            printf("%s: %d lines match the code\n", path, line - 1);
            return 0;
        }
        if (ra == NULL || rb == NULL || strcmp(a, b) != 0) {
            fprintf(stderr, "%s:%d differs from what the code produces.\n"
                    "If the protocol was changed on purpose, run tools/update_vectors.sh.\n", path, line);
            return 1;
        }
    }
}
