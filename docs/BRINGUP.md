# Board bring-up

How to flash the test apps, what each test should show, and what a failure usually means.

**Status:** both test apps build and cover every test in the brief. The beltpack app has run on real packs since
2026-12-03, and some of its limits come from those runs; the base station app has not run on a NANO yet. Treat a
first session as a test of the test apps too, and send the log whatever happens.

## From the browser, with no ESP-IDF

Every release carries the test apps, and the [flasher](https://defeatedwarrior.github.io/flasher.html#beltpack-test)
installs one and runs it in a console on the page, from Chrome or Edge on a computer:

1. In the flasher's **Hardware tests** section, pick the board: the beltpack, or the base station build that suits
   its ESP32-P4 ([which build](#which-build-check-the-esp32-p4s-revision-first)).
2. Plug the board in. A beltpack that has never had firmware only stays on while its side button is held, so hold it
   from plugging in until the install has finished; its port may appear and vanish until then, and installing still
   works. A base station needs the NANO's USB-C port and no buttons.
3. Click **Install** and choose the port. Like any install from the browser, it erases the board's settings and
   pairing.
4. Close the install window, click **Connect** and choose the same port. Opening the port doesn't restart the board,
   and the console reconnects by itself when the board restarts.
5. Click **Automatic tests** and fix what they find, then **All tests** for the hands-on ones. Or type a test's name
   or number, with any settings after it (`ping 10 500`). The tests, and what their results mean, are the same as
   from a terminal: see the tables below.
6. **Save the log** to keep the results or send them.

For the radio tests with two boards, open the page in a second window and connect it to the other board. When a
beltpack passes, install the beltpack firmware from the top of the same page.

## One-time setup on the Mac

ESP-IDF v6.1 is installed in `~/esp/esp-idf-v6.1`. In each new terminal, before building or flashing:

```bash
. ~/esp/esp-idf-v6.1/export.sh
```

## Beltpack

Before powering a board for the first time: check for shorts from 3V3, SYS and VBUS to GND with a meter (test pads TP4,
TP2, TP1 and TP5), and check the 10-way link cable is pin 1 to pin 1 (a reversed cable puts 3.3 V on a dial line).

### Build

```bash
cd Firmware/bringup/beltpack_test
```

```bash
idf.py build
```

### First flash of a new board

The regulator is only on while the side button is held or the firmware holds it on, and a blank module has no firmware.

1. Power the board: a cell on J11 (pin 1 is +), or just the USB cable.
2. **Hold the side button down and keep it down.**
3. Plug in USB. A serial port named `/dev/cu.usbmodem…` should appear (`ls /dev/cu.usbmodem*`).
4. Flash, still holding the button:

   ```bash
   idf.py -p /dev/cu.usbmodemXXXX flash monitor
   ```

5. When the test menu appears, let go. The app has latched the power on.

A blank module restarts over and over, so its port can appear and vanish every second or two. Flashing usually works
anyway: on a new pack on 2026-12-05 it did at the first attempt. If it doesn't, or no port appears at all: unplug,
short test pad **TP7 (IO0) to ground**, hold the side button, plug in, and flash. Remove the short afterwards.

Later flashes should need no button: the app latches the power pin so it survives the restart into the flashing mode.
That is not proven on hardware yet. If the port vanishes part-way through a flash, hold the button and try again, and
tell me.

**Since 2026-12-03 the beltpack app uses its own partition table** (two app slots, `beltpack/partitions.csv`). The
first flash after that change must be a full `idf.py flash` (bootloader, table and app), not `app-flash`. Settings
survive it: NVS did not move. After that, firmware can also go in from setup mode's page (`docs/OPERATING.md`).

To leave the monitor: `Ctrl-]`. To save a log to send:

```bash
idf.py -p /dev/cu.usbmodemXXXX monitor | tee beltpack1.log
```

### Running tests

Type a test's name or number, `auto` for the tests that need nobody, or `all` for everything in order. Each check
prints what it read and what it expected:

```
[  12345] == 3 i2c: I2C scan: every chip at its address, nothing extra
[  12351]    ok    main expander: 0x21 answers
[  12352]    FAIL  MAX17048 fuel gauge: 0x36 does not answer: powered from the cell: is a battery fitted?
[  12360] RESULT i2c: FAIL (1 of 10 checks failed)
```

To save a run to a file (to send, or compare later), `tools/console.py` types the commands and records everything:

```bash
python tools/console.py -p /dev/cu.usbmodemXXXX --reset --log beltpack-bringup.log auto
```

On a bare ESP32-S3 board with none of the beltpack's chips, `auto` takes about a second: `chip` passes and every
other test fails at once with its hint, nothing hangs (checked on a LOLIN S3 Pro).

Run `auto` first. Fix what it finds before the hands-on tests: most of them depend on I2C working.

| Test | What it does | A pass looks like | If it fails |
|---|---|---|---|
| `chip` | Reads the module's flash and PSRAM sizes, ID and last reset reason | 8 MB flash, 8 MB PSRAM | Wrong module variant, or a module fault. A reset reason of "brown-out" means the 3.3 V rail dipped |
| `power` | Checks PWR_HOLD reads high and the side button reads released | Both as expected, and the app keeps running with the button released | Pack dies on release: D3, R7, R9 or IO17. Button reads pressed with nothing touching it: Q2 or SW1 |
| `i2c` | Checks the bus idles high, then looks for every chip | 0x18, 0x1A, 0x20, 0x21, 0x28, 0x36, 0x3C, 0x3D answer and nothing else | One chip missing: that chip's joints or supply. All top-board chips missing (0x20, 0x28, 0x3C, 0x3D): link cable. Nothing at all: SDA or SCL shorted. 0x36 missing: no battery. An extra address: a wrong address strap |
| `expanders` | Reads all 32 expander pins at rest | Buttons and unused pins read 1, OLED reset and LED enable read 1 | A 0 on an unused pin is a solder bridge to ground. A 0 on a button is a stuck or bridged switch |
| `gauge` | Reads the fuel gauge | A MAX17048 version, 3.0 to 4.35 V, 0 to 100 % | No answer: no battery, or the TDFN's joints. Voltage far from a meter reading on J11: gauge joints |
| `charger` | Reads the charger's status pins and USB present | USB present = 1 (the console is on USB), and not "charging" and "done" together | USB present 0: R10/R11. "Idle" with a flat battery fitted: no thermistor and R5 not fitted, or TP4056 joints |
| `accel` | Reads the accelerometer ID and ten samples | ID 0x33, total about 1000 mg with the board still | No answer or wrong ID: the LGA's hidden joints (reflow it; there is a spare). Stuck values: same |
| `keys` | Waits for each of the 8 buttons to be pressed and released | All 8 seen, and the interrupt line goes low on a press | One never seen: that switch or its expander pin. Interrupt never low: INT line (IO16, link cable pin 5) |
| `dials` | Asks for 5 clicks each way on each dial | At least 4 steps each way, opposite signs, the other dial still | No steps: A/B not arriving (link cable pins 6 to 9). Same sign both ways: one phase stuck. Other dial moves: lines shorted. It also prints steps per click: tell me the number |
| `leds` | Resets the LED driver, then lights each light red, green, blue | Each light shows the three colours in that order, then all white together | Chip not answering: EN low or QFN joints. Wrong colour order or one colour missing on one light: that LED's orientation or joints |
| `oled` | Resets the panel, lights every pixel, then shows a test picture | Solid white, then a border on all four edges with "TOP LEFT" at the top left | Blank: tail soldering (pins 11 to 13 are I2C, 17 is reset, 26 to 29 the pump capacitors). A missing edge or a noisy stripe: tell me, the column offset needs changing. Upside down: tell me |
| `motor` | Three buzzes | You feel them | Q4, D11, motor leads |
| `lamp` | Flashlight on for 1.5 s | It lights | D10 polarity, R34, Q3 |
| `codec` | Starts I2S and the codec, checks its ID and reads a register back | Device ID 0x01A, register 6 reads back 0x000 | No answer or wrong ID: the QFN's joints, or its 3.3 V through FB1. Read-back wrong: SDA joint |
| `tone` | Plays a 1 kHz tone in the XLR earpiece, then in both 3.5 mm earpieces | You hear both, at a comfortable level | Neither: I2S lines (IO4, IO5, IO6, IO15). XLR silent: R27/R28, the J3 wires, a bridge on R29. One 3.5 mm ear silent: C35/C36 or the jack |
| `xlr` | Loops the XLR mic to its earpiece for 10 s and prints the level every second | You hear yourself; speech reaches above −40 dBFS and stays below −1 dBFS | Samples all identical: DIN (IO7) or MCLK. Very low level: mic wiring (J3 pins 1 and 2, R20, C29), or the dynamic mic needs the optional preamp. Send me the "quietest second" figure |
| `jack` | The same for the 3.5 mm headset | As above | Very low level: no mic bias (R32), C37, or a 3-pole plug |
| `sense` | Reads the jack sense voltage with the bias off, on, and after you plug a headset in | Under 0.2 V, about 2.9 V, then clearly lower | 0 V with bias on: MICBIAS, R32 or R33. No drop when plugged: a headset without a mic. Send me the three numbers: they set the thresholds |
| `radio` | Resets the radio, loads Semtech's chip patch, calibrates, then checks the ID, error flags, supply, interrupt line and SPI speeds | Version 01.18, patch loaded, no error flags, about 3300 mV, interrupt line rises, no wrong reads up to 12 MHz (the firmware's speed) | "Stopped at: read version" with BUSY stuck high: BUSY (IO14), NRESET (IO47) or the module's 3.3 V (FB2). Version 00.00 or FF.FF: an SPI line (IO10 to IO13, R13 to R16). "Crystal did not start": the module. Interrupt never rises: DIO6 (IO21). Send me the fastest clean SPI speed |
| `off` | Releases the power latch (run by name only) | The pack switches off, even on USB. The side button turns it back on | Still running: side button held, or D2/D3/R7 |

Things to tell me from the first session, because the firmware depends on them:

1. Did a second flash work without holding the button?
2. The dial test's "steps per click" for each dial.
3. Whether the OLED picture is the right way up, with all four border edges.
4. From `xlr`, `jack` and `sense`: the level and voltage figures they print.
5. Whether "USB present" reads 0 when you unplug USB while running on the battery (watch for the OLED staying on; a
   later version shows it on screen).

### Radio tests with two boards

These transmit, so fit antennas first (or 50 ohm loads). They are run by name, not by `all`. All of them use 921.5 MHz.

| Test | What it does | A pass looks like | If it fails |
|---|---|---|---|
| `pong [seconds]` | Answers pings for 3 minutes (or the time given). Start this on one board first | "N pings answered" | Nothing heard: the other board's `ping` is not running, or an antenna or U.FL lead is off |
| `ping [dBm] [count]` | Sends 200 pings at 0 dBm (or as given) and reports how many were answered, the signal strength each way, how far it is above the noise, the frequency offset and the round-trip time | Nearly all answered with the boards a metre apart | "Did not finish sending": the PA or the interrupt line. All lost at a metre: antenna path (C16, the switch U7, C18/C19, U.FL). Send me the whole report |
| `ant [dBm]` | 60 pings on antenna A, then 60 on antenna B | Both answered. Then unplug one antenna and run it again: that side should drop by 20 dB or more | No difference with an antenna unplugged: the switch is not switching (IO48, R18, U7) |
| `carrier [seconds] [dBm] [kHz]` | A steady unmodulated carrier, by default 15 s at +10 dBm on 921.5 MHz, for a spectrum analyser, SDR or power meter | A single clean line at the set frequency | Nothing: PA or antenna path. Off frequency by more than about 20 kHz: tell me |

FLRC gives no signal-to-noise figure, so the report shows how far each reply was above the board's measured noise
floor instead. For a range walk: `pong 600` on one board, then repeat `ping 10` on the other as you move away.

## Milestone 1 on a beltpack: the audio loop

Once a beltpack passes its bring-up tests, flash the real firmware instead:

```bash
cd Firmware/beltpack
```

```bash
idf.py -p /dev/cu.usbmodemXXXX build flash monitor
```

With no base in range you hear only sidetone (your own voice at once, inside the codec chip): the earpiece now
carries the radio. To hear yourself a moment later through Opus, as in milestone 1, use `set loop codec`; or
`radio sim` then `radio talk 1` to go through the whole radio link to a virtual base and back. Type `help` for the
commands. The ones that matter:

| Command | What it does |
|---|---|
| `stats` | Measurements since the last `stats`: encode and decode time per frame, CPU share, mic level, stack left |
| `watch 30` | The same, once a second for 30 s |
| `show` | Every setting, what it allows, and which headset is in use |
| `set loop codec` / `direct` / `off` / `radio` | Opus loopback, Opus bypassed (to compare), silence (sidetone only), or back to the radio (the default) |
| `radio` | The link: looking for a base, joining or connected, signal per antenna, counters, timing, radio health |
| `radio sim [ppm] [loss]` | Use a virtual base on this chip instead of the LR2021 (default: its clock 25 ppm off, no loss). `radio real` goes back |
| `radio pair [s]` | Put the virtual base (or the test base, `radio base`) into pairing mode for 120 s (or as given). Then **Menu** > **Pair to base** on a pack: both print the code (`press menu`, `press left 11`, `press enter`, `press enter 2600` do the same from the console) |
| `radio talk 1` | Hold talk key 1 open, so the mic goes out (`radio talk 0` closes it) until the keys are wired in |
| `set side 0` … `8` | Sidetone off, or -15 to +6 dB |
| `set gain_xlr 40`, `set gain_jack 0`, `set boost_jack 8`, `set vol -6` | Mic gain for each headset and earpiece volume, in dB |
| `set cx 0` … `10` | Opus effort: lower is less CPU, higher is better sound (default 1; 2 and up do not fit) |
| `set band 6000` / `8000` | Highest audio frequency sent; loss recovery only works at 6000 with complexity 1 |
| `set vbr 1` / `0` | Variable bit rate (default, cheaper) or constant |
| `bench` | Time Opus on this chip at every complexity (`bench modes 1` compares settings); live audio pauses |
| `set loss 10` | Throw away 10 % of frames on purpose, to hear what loss recovery does |
| `set fec 0` / `1`, `set depth 1` / `2` | Loss recovery off or on; playout buffer one or two frames |
| `set headset auto` / `xlr` / `jack` | Which headset: by jack sense, or forced |
| `set defaults` | Every setting back to its default |
| `timing 60 all` | Runs the radio's frame clock for 60 s against a simulated base while Opus and flash writes load the other core; reports how late each radio event was. No radio is used. Live audio may stutter meanwhile |

Settings are kept through power-off (in NVS) and come back at the next start; `set loss`, `set loop` and the
`radio` commands are test aids and are not kept.

What I need back (paste the output):

1. `stats` after a minute of talking at the default settings, and at `set band 8000`: this is the CPU load the brief
   asks for. (`bench` already gave the figures for Opus alone on a bare ESP32-S3; this checks the whole loop.)
2. The "audio stack free" figure from those.
3. How `set loss 10` sounds with `set fec 1` against `set fec 0`, and with `set depth 1` against `2`; and whether
   `set band 8000` (no loss recovery at complexity 1) sounds noticeably better than the default 6000.
4. Whether sidetone is in both ears on the 3.5 mm headset, and loud enough on the XLR one.
5. Whether plugging and unplugging the 3.5 mm headset switches headsets by itself (the log says when it does).
6. The start-up line `flash chip id ……`, from each beltpack. It decides whether flash auto-suspend can be turned on
   (DECISIONS, "Flash writes and the radio").
7. `radio sim`, `radio talk 1`, then after a minute `radio` and `stats`: whether you hear yourself through the link,
   and the counters.

### Pairing, setup at switch-on and the battery cut

1. **Pairing:** on one pack, `radio base`, then `radio pair`. On the other, Menu > **Pair to base**, Function. Both
   show the same 4-digit code (the base pack prints it on the console); hold Function on the new pack. It says
   "Paired" and joins. `pair` on its console then shows the base pack's network.
2. **Setup at switch-on:** hold Menu, press the side button, keep holding Menu until it buzzes: the setup screen with
   the QR code appears.
3. **Battery cut,** with a bench supply on J11 instead of a cell (fit R5, no NTC) and USB unplugged: set 3.6 V, then
   lower it to 3.25 V. Within about 12 s the screen says "Battery empty", it buzzes and the pack switches off. The
   console shows `battery empty: cell … mV`. Back at 3.4 V it stays on. Send me the gauge's reading (`battery`) at
   3.25 V against the supply's own meter, so the threshold can be checked.

### Key profiles

One pack is enough: `radio sim` gives it a virtual base. (With two packs, run the same on the test base pack,
`radio base`; it sends to the first pack that joined.)

1. `radio say keys 5 2l 3t -`. The tiles read CH 5, CH 2, CH 3 and blank, with level bars on the first two only.
   Keys 1 and 3 light dim white, keys 2 and 4 stay dark, and `radio` shows `keys 5, 2 listen, 3 talk, -`.
2. Tap key 2: no red light, and the bottom line says "Listen only"; then the left dial sets key 2's level. Tap key 3:
   it talks (red); tap again to stop. The right dial does nothing, since neither key 3 nor key 4 listens.
3. Switch off and on: the tiles read the same from the start-up screen on, before the pack has joined anything.
4. `radio say keys 1 2 3 4` puts the default back. A factory reset does too.

## Milestone 2 on two beltpacks: the radio link

Both beltpacks run the normal firmware. Until the base station firmware exists, one of them acts as the base:

1. On the first, type `radio base`.
2. On the second, nothing: within a second or two its log says `connected to cell 1 as pack 1`. Type `radio talk 1`
   and talk: the first beltpack is not listening (it has no mic path as a base), but the second hears itself through
   the base.
3. A third beltpack: the slot plan now gives each pack 720 µs up and 860 µs down, 10 a cell, so a third can join in
   slot 1. That is the first test of the base turning round between neighbouring uplinks: `radio` on the base should
   show no uplinks missed beyond the joins.

What I need back:

1. `radio` on both boards after a minute, a metre apart: beacons missed, uplinks skipped, downlinks lost, "latest
   wake", "unfinished packets" and radio errors should all be at or near 0. Send the whole output from both boards.
2. The same with the packs 10 m apart through a wall, and with one antenna unplugged on the pack.
3. Whether the audio through the link sounds the same as `set loop codec`.

First tried on 2026-12-05 with the packs side by side: the second pack joined at its first request, and over 95 s
nothing was skipped or lost except one uplink at the join (DECISIONS, 2026-12-05). On the test base, `radio` shows how
far from the expected moment the pack's packets arrive (then −3 to +10 µs): twice the error in the pack's send timing.
Beyond ±40 µs they are missed. If uplinks are being missed at a metre, that line says which way to move
`TX_START_US`, and a scope on DIO6 of both boards is the next step.

## Base station

The NANO has two USB ports with different jobs:

- **USB-C:** flashing and the test console (it goes to a serial chip, not to the ESP32-P4's USB).
- **USB-A:** the host port, where the operator's beltpack plugs in.

### Which build: check the ESP32-P4's revision first

ESP32-P4 chips before revision 3.0 and from 3.0 on need different builds, and one will not run on the other. Plug the
NANO's USB-C into the Mac and run:

```bash
python -m esptool -p /dev/cu.usbmodemXXXX chip-id
```

It prints a line like `Chip type: ESP32-P4 (revision v1.3)`. (The port may be named `/dev/cu.wchusbserial…`.)

The standard build needs revision 3.1 or later, ESP-IDF 6.1's default. A revision 3.0 chip runs neither build: build
the standard one with **Minimum Supported ESP32-P4 Revision** set to v3.0 (`idf.py menuconfig`).

The browser flasher can't show the revision. Install the revision 3.1 build first; if the console then shows
`chip revision check failed`, or the board never reaches the test menu, install the 0.x and 1.x build instead.

### Build and flash

```bash
cd Firmware/bringup/base_test
```

Revision 3.1 or later:

```bash
idf.py -p /dev/cu.usbmodemXXXX build flash monitor
```

Revision 0.x or 1.x:

```bash
idf.py -B build_rev1 -D SDKCONFIG=sdkconfig.rev1 -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.rev1" -p /dev/cu.usbmodemXXXX build flash monitor
```

No buttons are needed: the NANO's serial chip resets it into flashing mode by itself. The first build downloads
Espressif's USB host library (a few hundred kilobytes).

### Tests

| Test | What it does | A pass looks like | If it fails |
|---|---|---|---|
| `chip` | Prints the chip revision, checks flash and PSRAM sizes | 16 MB flash, 32 MB PSRAM | PSRAM 0: tell me, the PSRAM settings need adjusting for this NANO |
| `i2c` | Checks the bus idles high, then looks for every chip | 0x18 (the NANO's codec), 0x21, 0x3C and nothing else | 0x18 missing: the NANO is not seated. 0x21 missing: the TCA9555 or the carrier's 3.3 V regulator U3. 0x3C missing: OLED module pin order (must be GND, VCC, SCL, SDA) |
| `expander` | Reads all 16 expander pins at rest | Keys read 1, unfitted radio pins read 1 | A 0 on a key: stuck or bridged. A 0 on an unfitted pin: a solder bridge to ground |
| `radio` | As on the beltpack | As on the beltpack | BUSY is GPIO5, NRESET GPIO3, DIO6 GPIO4, SPI GPIO20 to 23 with R4 to R7 |
| `keys` | Waits for the four talk keys, Menu, Back and the dial's push | All 7 seen, interrupt line low on a press | One never seen: that switch. Interrupt never low: GPIO26 or R11 |
| `dial` | Asks for 5 clicks each way | At least 4 steps each way, opposite signs | No steps: ENC1 joints, R12/R13. Tell me the steps for 5 clicks |
| `leds` | Lights each of the 12 lights red, green, blue, then all white | Talk key lights 1 to 4, then pack lights 1 to 8, each showing the three colours in order | None: level shifter U7 or R14. Stops part-way: the first dark light or the one before it. Wrong colours: tell me |
| `oled` | Lights every pixel, then shows a test picture | As on the beltpack | Blank with 0x3C answering: contrast or a faulty module. Shifted picture: tell me |
| `eth` | Starts Ethernet, waits for a link, then for a DHCP address | Link up at 100 Mb/s full duplex, an address and gateway printed | Needs a cable to a network with a DHCP server. PHY not found: the NANO |
| `usb` | Waits 30 s for a beltpack on the USB-A port | A device with ID 303A:1001 at full speed | Nothing: the pack must be switched on (side button), the cable must carry data, and it must be the USB-A port |
| `pong`, `ping`, `ant`, `carrier` | As on the beltpack | As on the beltpack | The antenna switch here is expander pin P07 through R9 |

Things to tell me from the base's first session:

1. The chip revision `chip` prints.
2. The fastest clean SPI speed from `radio`.
3. The dial's steps for 5 clicks.
4. Whether a beltpack on USB-A also charges (its charge light or the pack's `charger` test).
