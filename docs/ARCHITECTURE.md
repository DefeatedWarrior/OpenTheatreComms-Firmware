# Architecture

The living description of how OpenTheatreComms works and where each part lives in the code. `DECISIONS.md` records why;
`PROTOCOL.md` has the packet formats; `BRINGUP.md` is the hands-on guide.

**Status key:** *built* means written and compiling; *tested on the Mac* means it also has passing unit tests; nothing
has run on real hardware yet.

## The three parts

| Part | Hardware | Job |
|---|---|---|
| Beltpack | ESP32-S3, LR2021 radio, NAU88C22 codec | A person's station: mic, earpiece, four talk keys, two dials, display |
| Base station | ESP32-P4-NANO, LR2021 radio, Ethernet | Bridges radio to Ethernet and keeps the frame clock. Can also mix a small show alone. The operator's headset is a beltpack on its USB-A port |
| Mixer server | Linux PC, Go | Decodes every pack, makes each listener's personal mix, owns the configuration and the web page |

## Radio and frame

- LR2021 in FLRC mode, 1.3 Mb/s on air with 3/4 coding (0.975 Mb/s of data), 1.33 MHz channels in 917 to 928 MHz.
- Every cell runs a 20 ms frame and hops channel each frame:
  `beacon | join | uplink per pack | mix gap | downlink per pack`.
- The beacon carries the slot plan, so slot times can change on the base without touching the packs.
- Audio is never resent. Control messages ride in the same packets and are repeated until acknowledged.
- Details: `PROTOCOL.md`. Slot times are placeholders until milestone 2 measures the radio.

## Audio path

16 kHz mono, 20 ms frames, Opus at 24 kb/s, never more than 64 bytes a frame (the radio slot), with a low-rate copy of
the previous frame in each packet for loss recovery. The packs send audio up to 6 kHz; the server's mixes carry up to
8 kHz. See "Codec settings" below for why.

```
Talker's pack                     Base / server                     Listener's pack
mic -> codec chip -> I2S          radio -> decode each talker       radio -> playout buffer
    -> drift buffer               -> personal mix per listener          -> decode / recover / conceal
    -> Opus encode                   (own voice left out)               -> drift buffer -> I2S
    -> radio uplink slot          -> Opus encode -> downlink slot       -> codec chip -> earpiece
sidetone: mic -> earpiece inside the codec chip, no digital delay
```

- **Sidetone** is the codec chip's analogue bypass, so it has no delay and does not depend on the processor.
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
  any size up to the 64-byte slot) saves about a third. The slot is sized for 64 bytes anyway, so nothing is lost.
- **Opus 1.6 leaves the loss-recovery copy out at complexity 0**, and in wideband (audio to 8 kHz) below complexity 2.
  At complexity 1 it is only sent if the band is 6 kHz (Opus narrows it by itself otherwise). Without the copy a lost
  frame can only be guessed: 63 to 77 % error on the lost frame, against 6 % with it (`test_codec`).
- **Below 24 kb/s** Opus narrows the band further to make room for the copy, so 24 kb/s is the floor.
- **Stack:** Opus went 24.3 to 25.2 kB deep. The audio task's 48 kB can come down to about 36 kB once the full loop is
  measured on a real beltpack.

So the pack sends audio up to 6 kHz with loss recovery (`set band 8000` and `set fec 0` give 8 kHz without it; both are
adjustable). The downlink is encoded by the server on a PC, which can afford complexity 5 or more with 8 kHz audio and
loss recovery. **Base station mixing alone** encodes one stream per listener: at roughly the per-stream cost above, the
ESP32-P4 may manage only a few packs; it needs measuring on a NANO.

## Beltpack firmware (`beltpack/`)

- **Core 0:** radio only, driven by a hardware timer (not yet written).
- **Core 1:** the audio task (priority 20, static 48 kB stack; Opus needs about 25 kB) and the control loop
  (`app_main`: side button, jack sense, later keys, dials, display, battery).
- **Memory:** nothing is allocated once running. Opus states are static (15.3 kB encoder, 18.4 kB decoder), tasks and
  queues are static, and tasks talk through fixed-size queues.
- **Power:** the bootloader raises PWR_HOLD (`boot/pwr_hold`), the app latches it. Side button: tap = flashlight,
  hold = off.
- **Settings:** a table in `beltpack/main/pack_settings.c` (name, allowed values, default), kept in NVS by
  `components/otc_settings` and loaded before audio starts. A stored value the firmware no longer allows falls back
  to its default; a broken store means defaults, not a pack that will not start. Written only when someone changes a
  setting, from the console task, never from audio or radio.
- **Faults:** a chip that does not answer is logged and worked around; it never stops audio or the console.
- **Now (milestone 1):** mic to Opus to playout buffer to Opus to earpiece, back to back, with a console
  (`stats`, `watch`, `show`, `set`) to change settings and read CPU time per frame, stack use and levels, and `bench`
  to time Opus on the chip itself (runs without any of the beltpack's chips, so on a bare ESP32-S3 board too).

## Base station firmware (`base/`)

Not started. Planned: radio bridge with the frame clock locked to the network by PTP, standalone mixing on the ESP32-P4
when no server is present, the operator's beltpack as a local station over USB, and the web setup page.

## Mixer server (`server/`)

Started. `server/protocol` is the Go copy of `common/` (packets, beacon layout, hopping, join tags), and `server/mix`
of the C mixer (same rules, same limiter, sample for sample: 3 µs per 12-source mix on a Mac). They are tested against
`common/testdata/vectors.txt` and `components/otc_audio/testdata/mix_vectors.txt`, which the C code writes, so the
two cannot drift apart unnoticed; the packet decoders are also fuzzed. `server/opus` binds the system libopus with
the firmware wrapper's settings; at complexity 5 with 8 kHz audio and loss recovery an encode takes 0.14 ms on an
Apple-silicon Mac, so encoding twelve listeners' mixes takes under 2 ms of each frame. Planned:
one mix per listener per frame, configuration and web page, main and standby instances, programme feed, loss logging
for walk tests.

## Where the code is

| Folder | What | State |
|---|---|---|
| `common/` | Packet formats, frame timing, hopping, control retries, talk-key logic, join authentication | Tested on the Mac |
| `components/otc_drivers/` | Chip drivers: expander, LED driver, gauge, accelerometer, OLED, codec chip | Tested on the Mac |
| `components/otc_audio/` | Opus wrapper, playout buffer, drift buffer, mixer | Tested on the Mac; Opus timed on an ESP32-S3 |
| `components/otc_settings/` | Stored settings: table, checks, load and save through a store | Tested on the Mac and on an ESP32-S3 |
| `components/opus/` | libopus 1.6.1, unmodified, fixed point | Tested on the Mac through `otc_audio` |
| `components/lr20xx_driver/` | Semtech's radio driver, unmodified | Built |
| `components/otc_radio/` | Our radio layer: start-up, FLRC, send, receive | Built |
| `components/otc_esp/` | ESP-IDF glue: pin maps, I2C bus, radio SPI layer, NVS settings store | Built; I2C and NVS run on an ESP32-S3 |
| `components/otc_bringup/` | Test runner and shared radio tests | Runs on a bare ESP32-S3 |
| `boot/pwr_hold/` | Bootloader hook that raises PWR_HOLD | Built |
| `bringup/beltpack_test/`, `bringup/base_test/` | Board test apps | Built; `beltpack_test` runs on a bare ESP32-S3 |
| `server/` | Go mixer server: so far the protocol, mixer and Opus packages | Tested against the C vectors, fuzzed |
| `beltpack/` | Beltpack firmware, milestone 1 | Runs on a bare ESP32-S3 (console, settings, `bench`); audio needs a beltpack |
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
