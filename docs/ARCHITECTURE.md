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

16 kHz mono, 20 ms frames, Opus at 24 kb/s constant bit rate (60 bytes a frame), with a low-rate copy of the previous
frame in each packet for loss recovery.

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
| Encode, wait for the uplink slot, time on air | about 5 |
| Mix and send in the **next** frame's downlink | about 29 |
| Receive, decode | about 2 |
| Playout buffer: 1 frame deep / 2 frames deep | 0 / 20 |
| Output buffer and codec chip | about 11 |
| **Total** | **about 73 / 93** |

The brief's target is 50 to 60 ms. Getting there needs the mix for a frame to go out in the *same* frame (saves 20 ms),
which means a mix gap long enough to decode, mix and encode every pack: feasible for the PC server with up to about 8
packs, probably not for the base station mixing alone. The alternatives are 10 ms Opus frames, or accepting about 75 ms.
This is a decision for after milestone 2's timing measurements.

## Beltpack firmware (`beltpack/`)

- **Core 0:** radio only, driven by a hardware timer (not yet written).
- **Core 1:** the audio task (priority 20, static 48 kB stack to be trimmed once measured) and the control loop
  (`app_main`: side button, jack sense, later keys, dials, display, battery).
- **Memory:** nothing is allocated once running. Opus states are static (15.3 kB encoder, 18.4 kB decoder), tasks and
  queues are static, and tasks talk through fixed-size queues.
- **Power:** the bootloader raises PWR_HOLD (`boot/pwr_hold`), the app latches it. Side button: tap = flashlight,
  hold = off.
- **Faults:** a chip that does not answer is logged and worked around; it never stops audio or the console.
- **Now (milestone 1):** mic to Opus to playout buffer to Opus to earpiece, back to back, with a console
  (`stats`, `watch`, `show`, `set`) to change settings and read CPU time per frame, stack use and levels.

## Base station firmware (`base/`)

Not started. Planned: radio bridge with the frame clock locked to the network by PTP, standalone mixing on the ESP32-P4
when no server is present, the operator's beltpack as a local station over USB, and the web setup page.

## Mixer server (`server/`)

Not started. Planned: Go, one mix per listener per frame, configuration and web page, main and standby instances,
programme feed, loss logging for walk tests.

## Where the code is

| Folder | What | State |
|---|---|---|
| `common/` | Packet formats, frame timing, hopping, control retries, talk-key logic, join authentication | Tested on the Mac |
| `components/otc_drivers/` | Chip drivers: expander, LED driver, gauge, accelerometer, OLED, codec chip | Tested on the Mac |
| `components/otc_audio/` | Opus wrapper, playout buffer, drift buffer, mixer | Tested on the Mac |
| `components/opus/` | libopus 1.6.1, unmodified, fixed point | Tested on the Mac through `otc_audio` |
| `components/lr20xx_driver/` | Semtech's radio driver, unmodified | Built |
| `components/otc_radio/` | Our radio layer: start-up, FLRC, send, receive | Built |
| `components/otc_esp/` | ESP-IDF glue: pin maps, I2C bus, radio SPI layer | Built |
| `components/otc_bringup/` | Test runner and shared radio tests | Built |
| `boot/pwr_hold/` | Bootloader hook that raises PWR_HOLD | Built |
| `bringup/beltpack_test/`, `bringup/base_test/` | Board test apps | Built |
| `beltpack/` | Beltpack firmware, milestone 1 | Built |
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
