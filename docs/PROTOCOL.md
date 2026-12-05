# Air protocol

Version 0: still changing until milestone 3. The C code in `common/` is the reference; the Go server mirrors it and both
are tested against the same byte vectors (in `common/test/`). Multi-byte fields are little-endian.

Not covered yet: Ethernet messages between base and server, and audio encryption.

## Air

FLRC at 2.6 Mb/s with 3/4 coding, 16-bit preamble, 32-bit sync word, variable length with a 16-bit CRC
(`components/otc_radio`). Time on air is `otc_airtime_us` in `protocol.h`, the LR20xx driver's own formula:

| Packet | Bytes | On air |
|---|---|---|
| Join request | 18 | 120 µs |
| Beacon, full slot table and a join acknowledgement | 51 | 256 µs |
| Uplink or downlink, largest | 72 | 342 µs |

The sync word ends 19 µs into a packet; that is when the receiver time-stamps it.

## Frame

Every cell runs a 20 ms frame, and hops to a new channel every frame.

```
| beacon | join | uplink 0 .. n-1 | mix gap | downlink 0 .. n-1 | idle |
0                                                                  20 ms
```

- **Beacon:** the base, every frame. It carries the frame counter, the slot times and who owns each slot, so a pack needs
  no timing compiled in: change the slot plan on the base and every pack follows.
- **Join slot:** a pack that has the network key asks for a slot here.
- **Uplink slot:** one per pack, every frame, talking or not. A pack that is not talking sends the 8-byte header only.
- **Mix gap:** time for the mixer to turn uplinks into mixes.
- **Downlink slot:** one per pack, carrying that pack's personal mix.

Slot times travel in the beacon in 20 µs units (so 20 µs to 5.1 ms each). `otc_layout_*` in `frame.h` computes where
each slot starts. The default plan (`otc_cell_default_config`):

| Part | Time | Why |
|---|---|---|
| Beacon | 900 µs | 256 µs on air, time for the pack to read it and prepare its join request (about 320 µs at the first SPI speed, less now), the 220 µs its radio takes to start sending, and margin |
| Join | 400 µs | 120 µs on air, and time for the base to turn round to uplink slot 0: its receiver takes 160 µs to start |
| Uplink, each of 10 | 720 µs | 342 µs on air and the timing error, then time for the base to read the packet and start its receiver again (160 µs) before the next slot's guard |
| Mix gap | 2000 µs | The base or server mixes the previous frame's uplinks; see ARCHITECTURE.md, "Latency" |
| Downlink, each of 10 | 860 µs | One whole send: the send command and the radio's start (180 µs), 342 µs on air, the chip's 255 µs before it reports the send done, and the next packet's preparation |

That is 19.1 ms, leaving 0.9 ms idle; the pack in the last slot has its downlink about 450 µs before it must get ready for the next beacon. Will chose wider slots over every other slot, a running receiver or a lower Opus rate (DECISIONS.md, 2026-12-05); the slot times travel in the beacon, so a different plan needs a base update only. A lower Opus rate would shorten both slots and fit 11 or 12 packs.

## Hopping

The channel for a frame is `otc_hop_channel(seed, frame counter, channel count)`. Each run of *n* frames uses every
channel once in a shuffled order, the order changes every run, and no channel is used twice running. Cells with different
seeds collide on about one frame in *n*.

The seed is `otc_hop_seed(network ID, cell ID)`. Both IDs are in every beacon, so one beacon is enough for a pack to
follow the cell. The seed is not secret: anyone can follow the hopping by listening anyway.

## Finding and joining a cell

1. **Scan.** The pack parks on one channel for 2*n* + 1 frames, which is long enough for the cell's hopping to come
   round to it, then moves to the next channel and the other antenna. It takes a beacon only if:
   - the version and network ID match;
   - the hop sequence for that beacon's frame counter really lands on the channel it was heard on.
2. **Join.** Locked to the beacons, the pack sends a join request in the join slot of a frame whose beacon says the
   slot is open. The base opens the join slot only while it has a free slot. If no answer comes within 8 frames, the
   pack asks again. Each new request goes out at random, with a chance of 1, ½, ¼ and then ⅛ per open frame, so two
   packs whose requests collided are unlikely to collide again.
3. **Answer.** The base gives the pack its pack ID and a slot. A pack that has joined before gets the same pack ID,
   remembered by its permanent ID while the base runs. The answer goes out in the next 4 beacons, and the slot table
   in the same beacons already lists the pack. The pack accepts it only if the tag matches its latest request.
4. **Connected.** The pack sends an uplink every frame and listens for its downlink. When a beacon is missed it
   carries on from its frame clock, so audio keeps flowing. It listens for beacons on antennas A and B in turn, and
   sends and receives audio on whichever has been stronger recently.

**Keeping a slot.** The base frees a slot after 250 missed uplinks in a row (5 s). A pack that loses the beacon lock
(25 missed beacons, half a second) scans again. If the base still lists it in its old slot when it finds the cell,
it goes straight back to sending, keeping its control-message numbers. A pack whose slot no longer lists it joins
again.

Default channel plan: 7 channels, 918.0 to 927.0 MHz, 1.5 MHz apart (`hop.h`). This is a radio band setting: it changes
only with Will's say-so.

## Packets

Byte 0 of every packet is the type (high four bits) and flags (low four bits). A flag bit with no meaning yet is sent
as 0 and ignored when received, so a later version can give it one.

### Uplink (type 4): 8 bytes + control + audio + 4-byte tag, at most 72 bytes in all

The tables below are the packet before protection (at most 68 bytes); see Security for the tag and encryption.
A full Opus frame (60 bytes) fills the packet by itself. When a control block does not fit beside a frame's audio, the
block goes and that frame's audio is left out (the codec's loss recovery fills it in from the next frame). Control
blocks are rare, so this costs little.

| Byte | Field |
|---|---|
| 0 | Type 4. Flags: 8 = control block follows, 4 = no audio, 2 = talking to the last caller (Reply) |
| 1 | Pack ID, 1 to 254 |
| 2–3 | Sequence: low 16 bits of the frame counter |
| 4 | Low four bits: talk keys open (bit *n* = key *n*+1). High four bits: keys being called on |
| 5 | Battery percent in bits 0–6, bit 7 = charging |
| 6 | Low four bits: downlink signal strength step. High four bits: downlinks missed in the last 16 frames |
| 7 | Low four bits: control acknowledgement. High four bits: control number |
| … | Control block, if flagged: length (type + payload), type, payload (up to 22 bytes) |
| … | One Opus frame (up to 60 bytes), if any |
| … | Tag, 4 bytes (Security) |

The key and call bits are resent every frame, so a lost packet cannot leave a talk stuck open.

### Downlink (type 5): same shape

| Byte | Field |
|---|---|
| 0 | Type 5. Flags: 8 = control block follows, 4 = no audio (play silence), 2 = you are being called |
| 1 | Pack ID |
| 2–3 | Sequence |
| 4 | Caller's pack ID, 0 if none |
| 5 | Low four bits: someone is talking on the channel behind key *n*+1. High four bits: keys to flash for a call |
| 6 | The base's view of this pack's uplink: signal step and losses, as in the uplink |
| 7 | Control acknowledgement and number |

Signal strength steps are 5 dB: step 0 is −110 dBm or weaker, step 15 is −35 dBm or stronger.

### Beacon (type 1): 15 bytes + one byte per slot + optional control block + 4-byte tag

| Byte | Field |
|---|---|
| 0 | Type 1. Flags: 8 = join slot open, 4 = a server is mixing, 2 = server expected but quiet, 1 = control block follows |
| 1 | Protocol version |
| 2–3 | Network ID |
| 4 | Cell (base) ID |
| 5–8 | Frame counter |
| 9 | Number of slot pairs, 1 to 12 |
| 10–14 | Beacon, join, uplink, gap and downlink times, each in 20 µs units |
| 15… | Pack ID in each slot, 0 = free |
| … | Control block, if flagged: a join answer |
| … | Tag: SipHash-2-4 over everything before it, keyed with the network key, 4 bytes little-endian |

A pack ignores a beacon whose slot plan does not fit in 20 ms, or that says a server is both mixing and missing.

### Join request (type 2): 18 bytes

| Byte | Field |
|---|---|
| 0 | Type 2 |
| 1 | Protocol version |
| 2–3 | Network ID |
| 4–9 | The pack's permanent ID (its MAC address) |
| 10–13 | A fresh random number |
| 14–17 | Tag: SipHash-2-4 over bytes 0–13 and the current frame counter, keyed with the network key |

The base answers with a control block of type `JOIN_ACK` in a beacon: the pack's permanent ID, its new pack ID, its slot,
and a tag over those and the request's random number. A stranger without the key cannot make a valid request, a recorded
request fails in any later frame, and a pack only accepts the answer to its own latest request.

## Security

Every packet but the join request (which has its own tag) carries a 4-byte tag, so a radio without the network key
can neither steer packs nor talk into the show, and cannot listen.

- **Beacons** are readable (a pack must see the slot plan before it has a session) and tagged with SipHash-2-4 under
  the network key. A pack drops a beacon whose tag is wrong, so a stranger's or a forged beacon is never followed.
- **Session key.** When a pack joins, both ends make a key for that join alone: AES-128 with the network key over
  `'S'`, the pack's permanent ID (6 bytes), the request's random number (4 bytes, little-endian), the frame the
  request was sent in (4 bytes, little-endian) and the new pack ID. A fresh join always gives a fresh key.
- **Uplinks and downlinks** are AES-128-CCM (NIST SP 800-38C) with a 4-byte tag and a 2-byte length field. The 8-byte
  header is authenticated but left readable; the control block and audio are encrypted. The 13-byte nonce is:
  direction (0 up, 1 down), pack ID, the full 32-bit frame counter (little-endian), network ID (little-endian), cell
  ID, then four zeros. A key and nonce never repeat within a session, and a packet replayed in another frame fails.
- A packet whose tag fails is dropped and counted (`bad_tags`) as if it were lost. Audio is never held up by it.
- A locked pack drops a beacon whose frame counter is not the one it expects, and a pack that scans and finds its cell
  counting from a frame it has already sealed in forgets its session and joins again, so a recorded beacon cannot wind
  it back into used nonces (`stale_beacons`).
- A pack that returns to a kept slot without having joined (after losing the cell briefly) keeps its session; one
  that sends a new join request waits for the answer, because the base will have made a new key.

A 4-byte tag lets a forger hit one packet in 4 billion tries, at most 50 tries a second per slot: fine for a show,
where a forged packet is at worst one 20 ms frame of noise. Tests and Go mirror: `common/src/crypto.c`,
`server/protocol/crypto.go`, vectors `common/testdata/vectors.txt` (`session`, `seal`, `bcnseal`).

## Pairing

How a new pack gets the network ID and key from a base with nothing typed (`common/src/pair.c`; the person's side is
in `docs/OPERATING.md`, "Pairing a pack"). An X25519 key swap (RFC 7748) over the air, checked by a 4-digit code
that both screens show: a radio in the middle would have to swap keys with each end separately, and the two codes
would then differ.

1. **The base opens pairing** for a while (2 minutes on the test base). Its beacon carries a control block of type
   `PAIR_OPEN` (0x03) whose payload is the base's name (0 to 12 bytes), whenever no join answer is waiting to go out.
2. **The pack in pairing mode** takes beacons without checking their tag (it has no key yet), but only follows one
   with `PAIR_OPEN`. It sends a **pairing hello** (type 3, 14 bytes) in the join slot: type, protocol version, the
   base's network ID (2 bytes), its permanent ID (6), a fresh random number (4). No tag.
3. **The base gives it a slot** like a join answer: a `PAIR_SLOT` (0x04) block in the beacon, 12 bytes: the pack's
   permanent ID, the hello's random number, a pack ID and a slot. A pairing slot carries no audio and has no session.
4. **In its uplink slot** the pack sends **pairing up** (type 6, 36 bytes): type, pack ID, the frame's low 16 bits,
   its 32-byte X25519 public key. It repeats it every frame until answered.
5. **The base works out the answer away from its radio** (X25519 takes about 110 ms on an ESP32-S3) and meanwhile
   answers in the downlink slot with an empty **pairing down** (type 7, 4 bytes: type, pack ID, frame low 16 bits).
   Once ready, flag 0x08 is set and 56 bytes follow: the base's public key (32), the network key sealed (16) and its
   tag (8).
6. **Both ends** compute `SHA-256("OTC pair 0" | shared secret | base public key | pack public key)`. Bytes 0–15 are
   the pairing key; bytes 16–19, big-endian, modulo 10000, are the **code**. An all-zero shared secret (a bad public
   key) is refused. The network key is sealed with AES-128-CCM under the pairing key, 8-byte tag, 13-byte nonce
   `'P'` | permanent ID (6) | network ID (2, little-endian) | four zeros, and the network ID and permanent ID
   (little-endian ID first) authenticated.
7. **The person compares the codes** on the base and the pack and holds **Function** on the pack if they match. Only
   then does the pack store the network ID and key and join as usual. Nothing on the base changes.

Neither end keeps its X25519 key pair after pairing; both are made afresh each time. A base answers one pack at a
time; the slot is freed like a lost pack's when the pack goes quiet. Tests and Go mirror: `common/test/test_pair.c`
(RFC 7748 and FIPS 180-4 vectors), `test_link` `test_pairing` and `test_pairing_edges` (a full pairing beside a
pack talking, a closed window, a slow base, a radio in the middle), `server/protocol/pair.go`, vectors
`common/testdata/vectors.txt` (`sha256`, `pairing`, `pairhello`, `pairslot`, `pairup`, `pairdown`).

## Control messages

Configuration, key profiles and levels must arrive even though audio is never resent. Each header carries a 4-bit control
number and a 4-bit acknowledgement. The sender repeats its control block in every packet until the other end
acknowledges that number, then sends the next. Numbers run 1 to 15 and wrap; 0 means "none yet". Both ends start again
from zero when a pack joins. See `ctrl.h`.

| Type | Message | Direction |
|---|---|---|
| 0x01 | Join answer | beacon |
| 0x02 | Join refused | beacon |
| 0x03 | Pairing open (the base's name) | beacon |
| 0x04 | Pairing slot | beacon |
| 0x10 | Key profile | to pack |
| 0x11 | Listen levels | both |
| 0x12 | Name | to pack |
| 0x13 | Configuration | to pack |
| 0x14 | Talk off | to pack |
| 0x15 | Talkers | to pack |

Payload formats for 0x02 and 0x13 are defined in milestone 4.

**Key profile (0x10)**, 4 bytes, key 1 first: the key's channel (0 to 15, shown as CH 1 to CH 16) in bits 0–3, talks
on it (bit 4), listens to it (bit 5); bits 6–7 are zero, or the message is refused. A key that neither talks nor
listens has no channel. Until a pack is given one it uses key n on channel n-1, talking and listening; it keeps the
last one given for the next switch-on. A key that may not talk neither talks nor calls (its bit never goes up in the
uplink); the server mixes by the same profile in any case. `otc_key_profile_encode` and `_decode`, mirrored in
`server/protocol` and checked against the `keyprofile` and `keyprofilebad` vectors.

**Name (0x12)**, 1 to 12 bytes of printable ASCII, no terminator: the pack's name for this show ("DSM",
"FLY L"). The pack shows it in place of its number (the first 10 characters fit the status bar). An empty payload
clears it.

**Talk off (0x14)**, 1 byte: talk keys to close (bit n = key n+1; 0x0F = all). The base's "all talk off". The pack
closes them, latched or held (a held key stays closed until it is pressed again), buzzes once and says so.

**Talkers (0x15)**, 4 bytes: the pack ID talking on each key's channel, key 1 first, 0 for nobody or someone who is
not a pack (the base's own keys, the server). Sent when it changes; with several talkers on one channel, the one
who started first. The pack shows it beside the activity light ("P7 on CH 2").

**Listen levels (0x11)**, 4 bytes: the listen level of talk keys 1 to 4, 0 (off) to 15 (full), one byte each. A pack
sends it whenever a dial changes a level and again after every join; the base answers with its own when it changes
them (for example from the web UI), and the pack takes those as its new levels.

## Talk keys

`keys.h` holds the key behaviour used by both the pack and the base's operator keys:

- **Latching:** each press toggles talk.
- **Momentary:** talk while held.
- **Auto:** a tap latches; a hold (400 ms or more) talks only while held; any press on a latched key unlatches it.
- **Reply:** the pack's Function button, held, sets `reply` in the uplink and sends audio: the base routes it to
  the pack that last called (the downlink's `caller_id`).
- **Call:** a second tap within 350 ms of a tap sends a call on that key, for as long as it is held and at least one
  second. A double-tap leaves the key's talk state as it was before the first tap.

The three times are settings.

## Base and server

Over the show network, a base and the mixer server swap one UDP datagram per cell per frame (`server/wire`; the server
listens on port 4950 by default). Bases keep the frame clock; the server only follows the frame numbers it is sent.
Little-endian.

**Header, 12 bytes:** magic `0x544F` ("OT"), version 1, type (1 Up, 2 Down, 3 Roster, 4 Config), network ID (2), cell ID, number of
entries (at most 12, one per slot), frame counter (4). Up: the frame whose uplinks these are. Down: the frame whose
downlink slots are to carry them, the next one.

**Up entry** (base to server, one per uplink heard), 8 bytes then the audio: pack ID; talk keys (bits 0–3), Reply
(bit 4) and levels known (bit 5); keys calling (bits 0–3); battery % (bits 0–6) and charging (bit 7); signal strength
(dBm, signed); listen levels of keys 1 and 2 (low and high four bits), then of keys 3 and 4; audio length (0 to 60);
the Opus frame as the pack sent it. The levels are the pack's latest LEVELS message; until it has sent one since
joining, "levels known" is clear and the server keeps what it had.

**Down entry** (server to base, one per pack), 10 bytes then the audio: pack ID; flags (bit 0: someone is calling
it); activity (bits 0–3: someone is talking on that key's channel); caller's pack ID (0 none); keys to flash for the
call (bits 0–3); the pack talking on each key's channel (4 bytes, key 1 first, 0 nobody: whoever started first, never
the pack itself); audio length (0 to 60, 0 for silence); that pack's mix as one Opus frame. The base sends the talkers
on to the pack as a TALKERS message whenever they change.

**Roster** (type 3, base to server, once a second and whenever a pack joins or leaves): every pack holding a slot,
7 bytes each: pack ID, then its permanent ID (MAC, 6 bytes). The server keys a pack's name and key profile by its
permanent ID, since pack IDs are given out afresh at each join. Sent as a whole each time, so a lost one is put right
by the next.

**Config** (type 4, server to base, once a second): one entry per pack in that base's latest Roster: pack ID, its
key profile (the 4 bytes of a KEY_PROFILE message: as set on the server's page, else the default the server mixes
it by), name length (0 to 12), then the name (printable ASCII; empty when none is set). The base is to pass each on
to the pack, in a KEY_PROFILE (0x10) and a NAME (0x12) message, whenever it differs from the one last sent, so the
pack's tiles show its channels and its top line its name.

What changes rarely travels as state in every datagram rather than as messages, so a lost datagram costs nothing
the next one does not put right, and nothing needs acknowledging. A full datagram is 852 bytes, inside any
network's MTU. The server mixes a frame as soon as every base heard from in
the last second has sent its Up for it, or 6 ms after the first arrived; an Up later than that is counted as late
and dropped. No base firmware speaks this yet; `server/sim` stands in for one. Tests: `server/wire` (round trips,
truncation, fuzzing) and `server/serve` (a simulated base against the real server on the loopback).

