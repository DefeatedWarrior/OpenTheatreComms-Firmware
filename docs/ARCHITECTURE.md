# Architecture

The living description of how OpenTheatreComms works and where each part lives in the code. `DECISIONS.md` records why;
`PROTOCOL.md` has the packet formats; `BRINGUP.md` is the hands-on guide.

**Status key:** *built* means written and compiling; *tested on the Mac* means it also has passing unit tests; *runs on
the pack* means it has run on the first assembled beltpack (from 2026-12-03).

## The three parts

| Part | Hardware | Job |
|---|---|---|
| Beltpack | ESP32-S3, LR2021 radio, NAU88C22 codec | A person's station: mic, earpiece, four talk keys, two dials, display |
| Base station | ESP32-P4-NANO, LR2021 radio, Ethernet | Bridges radio to Ethernet and keeps the frame clock. Can also mix a small show alone. The operator's headset is a beltpack on its USB-A port |
| Mixer server | Linux PC, Go | Decodes every pack, makes each listener's personal mix, owns the configuration and the web page |

## Radio and frame

- LR2021 in FLRC mode, 2.6 Mb/s on air with 3/4 coding (1.95 Mb/s of data), 2.67 MHz wide, in 917 to 928 MHz.
  1.3 Mb/s reaches further, but at that rate only 11 packs fit a frame with full-size audio (DECISIONS.md).
- Every cell runs a 20 ms frame and hops channel each frame:
  `beacon | join | uplink per pack | mix gap | downlink per pack`.
- The beacon carries the slot plan, so slot times can change on the base without touching the packs.
- Audio is never resent. Control messages ride in the same packets and are repeated until acknowledged.
- Packets are capped at 72 bytes (342 µs on air), 4 of them the security tag. The default plan fits 10 packs in 19.1 ms of the 20 ms frame,
  with a 2 ms mix gap. Details: `PROTOCOL.md`.

### Link layer (`common/`, both ends)

The protocol logic for both ends lives in `common/`. It never touches a radio:

- `pack_link.c` is the pack's side: scan, join, connected, lost.
- `cell.c` is the base's side: beacons, joins, the slot table, dropping silent packs, and control messages per slot.

Each hands its radio task one step at a time (`radio_op.h`): "send these bytes at this moment on this channel" or
"listen from here to here". The task does it and reports what happened. On the boards the task drives the LR2021 on
the frame timer. On the Mac, `common/test/sim_air.h` stands in for the air. It gives every device its own drifting
crystal and passes on a packet only if the receiver was listening on that channel when the sync word arrived. It
also models collisions, loss on each antenna, and timestamp jitter. `test_link` runs a base and up to 13 packs
through it:

| Case | Result |
|---|---|
| Two packs, crystals +40 and −35 ppm, 10 s | Every uplink and downlink through, no beacon missed |
| 10 packs switched on together (the default plan's slots) | All joined after 1.4 s, despite 25 colliding join requests; an 11th sees the cell full |
| 10 % and 25 % loss, 30 s | 90 % and 75 % of audio through, the link never dropped |
| 20 control messages each way at 20 % loss | All arrived once, in order |
| Base silent 2 s | Packs lose the lock, then go straight back to their slots |
| Base silent 7 s, or one pack silent 6 s | Slots freed; the packs rejoin with their old pack IDs |
| Antenna B dead | Every downlink still through, on antenna A |
| A pack with the wrong network key | Never joins |
| Base restart (empty slot table, new frame counter) | Packs see they have no slot and rejoin |

The application talks to the link through hooks, called on the radio task: it fills in an uplink and receives a
downlink. On the beltpack those hooks copy to and from the audio task's queues (see "Radio task" below).

## Audio path

16 kHz mono, 20 ms frames, Opus at 24 kb/s, never more than 60 bytes a frame (the radio slot less its 4-byte tag), with a low-rate copy of
the previous frame in each packet for loss recovery. Packs and server both carry audio up to 8 kHz; the packs encode at
complexity 2, the least at which Opus sends the recovery copy in wideband. See "Codec settings" below.

```
Talker's pack                     Base / server                     Listener's pack
mic -> codec chip -> I2S          radio -> decode each talker       radio -> playout buffer
    -> boost and limiter          -> personal mix per listener          -> decode / recover / conceal
    -> drift buffer
    -> Opus encode                   (own voice left out)               -> drift buffer -> I2S
    -> radio uplink slot          -> Opus encode -> downlink slot       -> codec chip -> earpiece
sidetone: mic -> earpiece inside the codec chip, no digital delay
```

- **Sidetone** is the codec chip's analogue bypass, so it has no delay and does not depend on the processor.
- **Mic level:** the chip's gain stays low (3.5 mm: 0 dB) so a shout never clips its converter, which nothing later
  can repair. A digital boost after it (3.5 mm: 8 dB) sets the level, and a 2 ms look-ahead limiter (`limiter.h`)
  keeps every peak at -3 dBFS or under by easing the gain down, never by flattening the wave.
- **Clocks:** the codec chip is the I2S clock master. The ESP32 sends it 10 MHz (80 MHz divided by 8 exactly) and
  its PLL makes the 4.096 MHz converter clock. The ESP32-S3 has no audio PLL, so it could only make that clock by
  a fractional division, which jitters.
- **Loss:** a missing frame is rebuilt from the next packet if the playout buffer holds two frames, otherwise concealed.
  After 200 ms of nothing the stream is treated as stopped and goes silent.
- **Drift:** the pack's audio clock and the base's frame clock differ by tens of parts per million. A small buffer on
  each side of the codec absorbs it, stretching or squeezing one block by a single sample when needed.
- **Mixing rule:** a listener hears each talker once, at the level of the loudest channel they share; never themselves;
  and a private Reply comes through at full level whatever the channel levels.

### Delay from mouth to ear (estimate, to be measured in milestone 3)

| Stage | ms |
|---|---|
| Collect a 20 ms frame, plus Opus's look-ahead (measured: 6.4 ms) | 26 |
| Encode (up to 9 ms on the ESP32-S3), wait for the uplink slot, time on air | about 10 |
| Mix and send in the **next** frame's downlink | about 29 |
| Receive, decode | about 2 |
| Playout buffer: 1 frame deep / 2 frames deep | 0 / 20 |
| Output buffer and codec chip | about 11 |
| **Total** | **about 78 / 98** |

The brief's target is 50 to 60 ms. Getting there needs the mix for a frame to go out in the *same* frame (saves 20 ms),
which means a mix gap long enough to decode, mix and encode every pack: feasible for the PC server with up to about 8
packs, probably not for the base station mixing alone. The alternatives are 10 ms Opus frames (which would
roughly double the pack's encoding load per second, see below), or accepting about 80 ms.
This is a decision for after milestone 2's timing measurements.

### Codec settings (measured on an ESP32-S3, November 2026)

Measured with the `bench` console command on a LOLIN S3 Pro (the same ESP32-S3 with 8 MB octal PSRAM as the beltpack's
N8R8 module) at 240 MHz, beltpack build settings, Opus states in internal RAM. Times per 20 ms frame, synthetic speech
and noise, 250 to 1000 frames each:

| Setting | Encode avg / worst | Decode | Worst frame (encode + rebuild + decode) |
|---|---|---|---|
| Complexity 3, constant 24 kb/s, FEC (the first plan) | 18.1 / 29.7 ms | 1.0 ms | 152 % of the frame |
| Complexity 2, variable 24 kb/s, 8 kHz audio, FEC | 9.2 / 19.7 ms | 1.0 ms | 91 to 117 % |
| Complexity 1, constant 24 kb/s | 8.3 / 13.4 ms | 1.0 ms | 74 to 79 % |
| Complexity 1, variable 24 kb/s, 8 kHz audio, no FEC | 5.5 / 8.3 ms | 1.0 ms | 54 % |
| **Complexity 1, variable 24 kb/s, 6 kHz audio, FEC (now the default)** | **5.4 / 8.7 ms** | **1.0 ms** | **60 %** |

What this showed:

- **Opus is about four times slower on this chip than first assumed.** It is plain C here; the ESP32-S3's DSP
  instructions are not used. Bigger caches (32 kB instruction, 64 kB data) and quad-speed flash, now in
  `beltpack/sdkconfig.defaults`, gained about 15 %. Complexity 2 and up does not fit.
- **Constant bit rate is expensive**: SILK re-encodes a frame until it hits the exact size. Variable rate (each frame
  any size up to the 60-byte cap) saves about a third. The slot is sized for 60 bytes of audio anyway, so nothing is lost.
- **Opus 1.6 leaves the loss-recovery copy out at complexity 0**, and in wideband (audio to 8 kHz) below complexity 2.
  At complexity 1 it is only sent if the band is 6 kHz (Opus narrows it by itself otherwise). Without the copy a lost
  frame can only be guessed: 63 to 77 % error on the lost frame, against 6 % with it (`test_codec`).
- **Below 24 kb/s** Opus narrows the band further to make room for the copy, so 24 kb/s is the floor.
- **Stack:** Opus went 24.3 to 25.2 kB deep. The audio task's 48 kB can come down to about 36 kB once the full loop is
  measured on a real beltpack.

**Measured again on the first beltpack (December 2026), with real speech:** complexity 2, 8 kHz audio, loss recovery
took 10 ms to encode on average, 19.5 ms at worst: 56 % of the frame on average, and the worst frame just over 100 %.
The synthetic benchmark (above) overstated it. The I2S buffers hold 40 ms each way, so an odd long frame only uses up
slack: frame spacing stayed at 20.0 ms with no I2S errors. `stats` counts frames over 20 ms. Will heard 8 kHz as clearly
better, so it is now the default (`cx` 2, `band` 8000). Building Opus at -O3 instead of -O2 gained nothing.

Before that, the pack sent audio up to 6 kHz with loss recovery (`set band 8000` and `set fec 0` give 8 kHz without it; both are
adjustable). The downlink is encoded by the server on a PC, which can afford complexity 5 or more with 8 kHz audio and
loss recovery. **Base station mixing alone** encodes one stream per listener: at roughly the per-stream cost above, the
ESP32-P4 may manage only a few packs; it needs measuring on a NANO.

## Beltpack firmware (`beltpack/`)

- **Core 0:** the radio task only (priority 23, static stack), driven by the frame clock below
  (`beltpack/main/radio.c`, see "Radio task").
- **Core 1:** the audio task (priority 20, static 48 kB stack; Opus needs about 25 kB), the UI task (priority 5,
  every 20 ms: keys, buttons, dials, screen, lights, motor, fuel gauge; `beltpack/main/ui_task.c`) and the control
  loop (`app_main`: side button, jack sense).
- **UI:** the logic and screens are `components/otc_ui`, portable C tested on the Mac; the UI task only reads the
  chips, feeds it, and carries out its answer. Talk and call go to the radio task through its queue (never
  waiting), levels go to the base as a LEVELS control message, and settings changed from the pack are in force at
  once and written to NVS 2 s after the last change, so turning a dial does not write flash on every click. A key
  profile from the base (KEY_PROFILE) goes from the radio task's status onto the tiles and into NVS, written only
  when it differs from the one kept, so the tiles are right from switch-on. The
  dials use the pulse counters (full quadrature, 2 counts a click). The screen is redrawn only when the picture
  changes, at most 10 times a second. Controls and lights: `docs/OPERATING.md`.
- **Memory:** nothing is allocated once running. Opus states are static (15.3 kB encoder, 18.4 kB decoder), tasks and
  queues are static, and tasks talk through fixed-size queues. Development tools are the exception: `bench` takes
  its stack and codec states (83 kB) from the heap for the run.
- **Identity:** `beltpack/main/device.c` keeps the network pairing (ID and key), the pack's own name, whether the
  first-run screen was answered, and the setup-mode and pairing restart flags (RTC memory, so asking for them writes
  no flash). Unpaired packs use the development
  network. Factory reset erases the whole NVS partition.
- **Pairing** (`common/src/pair.c`, `docs/PROTOCOL.md` "Pairing"): the link and cell carry the pairing packets
  and hand the X25519 work out through hooks (`on_pair_answer`, `on_pair_request`), so the radio task never waits on
  it. On the pack, "Pair to base" runs the pairing screens in the UI task (`ui_pair.c`), which makes the key pair,
  checks the answer and shows the code (each X25519 about 110 to 160 ms); on Fn it stores the network and
  `radio_pair_stop` restarts the link on it. The virtual and test bases answer from a worker task on core 0 at
  priority 1, made with its stack from the heap the first time `radio pair` is used.
- **Setup mode** (`beltpack/main/setup_mode.c`, `setup_page.html`): a restart into a mode with no audio or radio.
  A WPA2 hotspot (OTC- and the last three bytes of the MAC, a random 8-character password), DHCP announcing the
  portal (RFC 8910), a DNS server answering every name with 10.0.0.1, and a web server: the page, a small JSON API
  (`/api/status`, `/api/settings`, `/api/name`, `/api/pair`, `/api/update`, `/api/done`, `/api/factory_reset`), and a
  redirect for everything else so phones show the portal. The UI task shows the QR code and password
  (`components/otc_ui`, `ui_setup.c`). This mode uses the heap freely; Wi-Fi and lwIP buffers are in PSRAM.
- **Flash:** `beltpack/partitions.csv`: NVS at 0x9000 (where the single-app table had it), two 3 MB app slots with
  rollback. A new firmware is on trial until it has run 10 s in the show (`main.c`).
- **Power:** the bootloader raises PWR_HOLD (`boot/pwr_hold`), the app latches it (`device_power_hold`). Side
  button: tap = flashlight, hold = off; nothing counts until the press that switched the pack on is let go. The UI
  task feeds each gauge reading (every 2 s) to the battery guard (`common/src/battery.c`): below the `off_mv` setting
  for 10 s, off USB, it shows "Battery empty", saves what the dials changed and calls `device_power_off`. Menu held
  for a second at switch-on starts setup mode (`main.c`).
- **Settings:** a table in `beltpack/main/pack_settings.c` (name, allowed values, default), kept in NVS by
  `components/otc_settings` and loaded before audio starts. A stored value the firmware no longer allows falls back
  to its default; a broken store means defaults, not a pack that will not start. Written only when someone changes a
  setting, from the console task, never from audio or radio.
- **Faults:** a chip that does not answer is logged and worked around; it never stops audio or the console. The UI
  task looks for a missing top board or fuel gauge again every second, and counts the top board gone after half a
  second of failed reads, so a loose cable mends itself without a restart.
- **Watchdog:** the task watchdog (3 s, then a restart) watches both idle tasks and the control loop. The control
  loop feeds it only while the radio, audio and UI tasks' loop counters keep moving (`device_watch_poll`), so a task
  that hangs or deadlocks restarts the pack within about 5 s; PWR_HOLD stays latched through the restart. The radio
  and audio tasks never call the watchdog themselves. `bench` and `timing` hold the check while they starve those
  tasks, and the watchdog only reports during them.
- **Fault record:** a start after a crash, a watchdog or a brownout adds one to a count in NVS and keeps the latest
  (kind, firmware version, and which task was stuck, passed through RTC memory). The `faults` console command and
  the setup page's status show it.
- **Now:** mic to Opus to the uplink, and the downlink to the playout buffer, Opus and the earpiece, with a console
  (`stats`, `watch`, `show`, `set`, `radio`) to change settings and read CPU time per frame, stack use, levels and
  the link's counters, and `bench` to time Opus on the chip itself. `set loop codec` joins the two halves back to
  back instead, as in milestone 1.

### Frame clock (measured on an ESP32-S3, November 2026)

`common/src/sync.c` locks the pack to the base's beacons. Each beacon's sync-word interrupt is stamped on the pack's
own microsecond clock. From those stamps a second-order loop keeps two values: where a frame started, and how long
the base's frame is in local microseconds. The start is kept to 1/65536 µs, because rounding it to whole
microseconds put a 19 ppm bias on the rate. Every event in later frames follows from those two values. When beacons
are missing the pack coasts and widens its windows by the remaining drift allowance. After 25 missed beacons
(half a second) it drops the lock. A beacon more than 300 µs from where it was predicted retakes the lock. The host
tests run it against simulated crystals, jitter and loss.

On the ESP32-S3, `components/otc_esp` provides a 1 MHz hardware timer whose interrupt is in internal RAM. The radio
task sleeps until 30 µs before each event, then spins on the timer for the rest. The `timing` console command runs
this against a simulated base: a crystal offset in ppm and beacon loss are given, and a load can run on core 1.
A beacon counts as heard only if the receiver opened in time, and the radio task skips any transmission it reaches
later than its guard, so a stall shows up as lost frames, never as a packet in another pack's slot. LOLIN S3 Pro,
60 s runs, base +25 ppm, 5 % of beacons lost:

| Load on core 1 | Worst wake-up | Events past the guard | Skipped or missed | Uplink against the base |
|---|---|---|---|---|
| None | 1 µs | 0 | 0 | within 3 µs |
| Opus encode and decode, continuously | 7 to 15 µs | 0 | 0 | within 3 µs |
| NVS write every 100 ms (600 writes) | 33 ms | 47 | 18 uplinks, 8 beacons, 10 downlinks | within 3 µs |
| Same, with flash auto-suspend | 37 µs (6 µs for uplinks) | 1 | 0 | within 3 µs |
| Opus and NVS writes, with auto-suspend | 358 µs | 10 | 2 uplinks, 2 beacons, 4 downlinks | within 3 µs |

The lock was never lost. **Flash writes are the one thing that can hold up the radio.** Without auto-suspend, ESP-IDF
turns the flash cache off while it erases or writes, and no task can run for up to 35 ms. Interrupt handlers in
internal RAM keep running. With auto-suspend the chip pauses the erase whenever code needs the flash. ESP-IDF only
allows that on flash chips it knows: on any other chip, start-up fails. So it stays off until the beltpack module's
flash chip is checked (DECISIONS, "Flash writes and the radio"). Settings and a changed key profile are the only
writes, and only when one changes, so without auto-suspend such a change can cost one or two frames.

### Radio task

`beltpack/main/radio.c` carries out the link's operations (`radio_op.h`) on the LR2021, one at a time:

1. **Ahead of time** (650 µs before the moment, or at once if that has passed): the antenna switch, then over SPI only
   what has changed since the last operation: the channel frequency (once a frame), the packet length, and for a
   transmission the packet into the chip's FIFO. After anything unusual (a skip, a failed command, a packet cut off
   or damaged) it starts from scratch: both FIFOs emptied, everything sent again, the flags cleared.
2. **At the moment:** one short command, SetTx or SetRx, timed by the frame timer to allow for the chip's start-up
   (180 µs for a transmission, measured with two packs; 160 µs for the receiver).
3. **Too late:** a transmission reached more than 30 µs late is skipped (the base listens from 40 µs early), and a
   window reached after it closes is skipped too. Both count as lost frames, never as a packet in another slot.
4. **Waiting:** the task sleeps until the chip's interrupt line (DIO6) rises or the deadline passes. The line's first
   rising edge is stamped in an interrupt handler in internal RAM; that stamp, less the chip's delay, is the sync
   word's time that the frame clock locks to. Then the task reads the flags, and for a packet waits for its end and
   reads it out with its signal strength.

The receiver's start-up was measured on one pack and the transmitter's with two (DECISIONS, 2026-12-05). Two packs
show only the sum of the send start and the interrupt's delay, so how it splits between them is still a guess. A radio
that does not answer is retried every 2 s, and after 20 failed commands in a row it is started again from reset.
Neither stops audio, which runs on the other core.

**Where it runs:** the task's whole path through a frame runs from internal RAM: `radio.c`, the link logic it calls,
the LR20xx driver and its HAL (`beltpack/main/linker.lf`), and FreeRTOS, the SPI master and the GPIO calls
(`sdkconfig.defaults`). From flash it shared the instruction cache with the audio core's Opus, came in cold every
frame and could not answer a beacon in the join slot. The SPI bus runs without DMA, which added about 8 µs to every
transaction; the HAL sends transfers longer than the SPI unit's 64-byte buffer in pieces while NSS stays low.

**To and from audio:** each 20 ms the audio task encodes the mic and puts the frame in a two-deep queue, dropping the
oldest if the radio has not taken it. The radio's uplink hook takes the newest. Audio goes out only while a talk key
is open; until the keys are wired in, `radio talk 1` holds key 1 open. The downlink hook puts each frame and its
sequence number in a four-deep queue, and the audio task feeds them to the playout buffer, which recovers or conceals
what is missing. The audio task is still paced by the codec chip's clock, not the base's. The two differ by tens of
ppm, so about once every ten minutes a frame is dropped or concealed. Pacing audio from the frame clock through the
drift buffers (`resync.h`) is the next step.

**Testing without a second radio:** `radio sim [ppm] [loss]` swaps the LR2021 for a virtual base station
(`common/vbase.c`): the real cell logic on its own drifting clock, with the air in between computed from when the
task really sends and listens. The pack's side is the real task with its real timing. The virtual base echoes the
pack's own audio, so with a headset the whole path through the link can be heard. On the Mac, `test_vbase` runs the
same virtual base against the pack link: every downlink echoed at ±100 ppm with both clocks wrapping, 80 % at 10 %
loss each way, and late transmissions skipped without losing the link.

**Two beltpacks before the base exists:** `radio base` makes a beltpack run the cell logic on its own LR2021. Each
pack then hears the first other pack talking (a pack alone hears itself). This is a test mix, not the mixer.

## Base station firmware (`base/`)

The cell logic (`common/src/cell.c`) is written and tested on the Mac; the ESP32-P4 project is not started. Planned: radio bridge with the frame clock locked to the network by PTP, standalone mixing on the ESP32-P4
when no server is present, the operator's beltpack as a local station over USB, and the web setup page.

## Mixer server (`server/`)

Started. `server/protocol` is the Go copy of `common/` (packets, beacon layout, hopping, join tags), and `server/mix`
of the C mixer (same rules, same limiter, sample for sample: 3 µs per 12-source mix on a Mac). They are tested against
`common/testdata/vectors.txt` and `components/otc_audio/testdata/mix_vectors.txt`, which the C code writes, so the
two cannot drift apart unnoticed; the packet decoders are also fuzzed. `server/opus` binds the system libopus with
the firmware wrapper's settings; at complexity 5 with 8 kHz audio and loss recovery an encode takes 0.14 ms on an
Apple-silicon Mac, so encoding twelve listeners' mixes takes under 2 ms of each frame.

The server runs (`server/cmd/otc-server`): `server/serve` takes one Up datagram per base per frame
(`server/wire`, PROTOCOL.md "Base and server"), waits until every live base has reported or 6 ms have passed, and
hands the frame to `server/engine`, which decodes each uplink, mixes each pack's mix-minus from its key profile
(default: key n on channel n-1, talk and listen) and the listen levels the pack's dials set (carried up in every
datagram), carries calls (shown 0.5 s), activity, who is talking on each key (carried down) and Reply,
conceals a lost talker for up to 3 frames, forgets a pack silent for 5 s, and encodes each mix. The Down datagram goes
back at once, for the next frame's downlink. 12 packs with 4 talking take 1.2 ms a frame on a Mac. Each pack's loss,
battery and signal are logged every 10 s for walk tests. `server/sim` (`cmd/otc-sim`) is a base with simulated packs;
`serve_test` runs it against the real server on the loopback at 0 and 10 % loss. `server/web` is the web page: the
network loop publishes a snapshot five times a second (`Server.Status`), so the page never touches the engine; the
page polls `/api/status` and shows each pack's permanent ID (from its base's Roster datagram), keys, levels, voice
meter, battery, signal and loss, and the mix time (last and longest in the last second). The page also sets each
pack's name and key profile (`POST /api/pack`), keyed by permanent ID because pack IDs change at each join:
`Server.Configure` hands the change to the network goroutine, which applies it between frames, writes the whole set to
the `-config` JSON file (a temporary file, then a rename, so a crash never leaves half a file), and applies it again
to whichever pack ID each Roster maps that permanent ID to. Names and key profiles go to the bases in a Config
datagram once a second (a pack not set up gets the default it is mixed by), for the bases to pass on as NAME and
KEY_PROFILE messages; `engine.KeyProfile` is `protocol.KeyProfile`, so what is mixed and what is sent cannot differ.
No base firmware speaks this protocol yet (see Base station firmware); `otc-sim` stands in for one. Planned: main and
standby instances, programme feed.

## Where the code is

| Folder | What | State |
|---|---|---|
| `common/` | Packet formats, frame timing, hopping, control retries, talk-key logic, join authentication, the pack's frame clock, the link logic for both ends (pack and cell) with a simulated air, and a virtual base for testing a pack's radio task | Tested on the Mac |
| `components/otc_drivers/` | Chip drivers: expander, LED driver, gauge, accelerometer, OLED, codec chip | Tested on the Mac |
| `components/otc_audio/` | Opus wrapper, playout buffer, drift buffer, mixer | Tested on the Mac; Opus timed on an ESP32-S3 |
| `components/otc_ui/` | Beltpack UI: keys, dials, menu, lights, motor, screens | Tested on the Mac |
| `components/otc_settings/` | Stored settings: table, checks, load and save through a store | Tested on the Mac and on an ESP32-S3 |
| `components/opus/` | libopus 1.6.1, unmodified, fixed point | Tested on the Mac through `otc_audio` |
| `components/lr20xx_driver/` | Semtech's radio driver, unmodified | Built |
| `components/otc_radio/` | Our radio layer: start-up, FLRC, send, receive | Built |
| `components/otc_esp/` | ESP-IDF glue: pin maps, I2C bus, radio SPI layer, NVS settings store | Built; I2C and NVS run on an ESP32-S3 |
| `components/otc_bringup/` | Test runner and shared radio tests | Runs on a bare ESP32-S3 |
| `boot/pwr_hold/` | Bootloader hook that raises PWR_HOLD | Built |
| `bringup/beltpack_test/`, `bringup/base_test/` | Board test apps | Built; `beltpack_test` runs on a bare ESP32-S3 |
| `server/` | Go mixer server: protocol, mixer, Opus, base datagrams, the frame engine, the network loop, a simulated base, the web page with pack set-up | Tested against the C vectors, fuzzed, end to end on the loopback; the page tried in a browser against the simulated base |
| `beltpack/` | Beltpack firmware: audio, radio task, UI, settings, setup mode, pairing, power, console | Runs on the pack: audio, UI, setup mode, and the radio task against the virtual base (pairing included). The radio task on the LR2021 against another board is still to be measured (milestone 2) |
| `tools/host_test.sh` | Builds and runs every Mac test | |

## Building and testing

```bash
Firmware/tools/host_test.sh
```

runs all the Mac tests (no boards, no ESP-IDF). For the ESP32 projects, in each new terminal:

```bash
. ~/esp/esp-idf-v6.1/export.sh
```

then `idf.py build` in the project's folder. `BRINGUP.md` covers flashing.
