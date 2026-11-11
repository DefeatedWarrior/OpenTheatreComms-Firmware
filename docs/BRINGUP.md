# Board bring-up

How to flash the test apps, what each test should show, and what a failure usually means.

**Status:** the beltpack app builds and covers everything except audio and radio (those tests are being written). The
base station app is not written yet. Nothing here has run on real boards yet: treat the first session as a test of the
test app too, and send the log whatever happens.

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

If no port appears, or it keeps appearing and vanishing (a blank module restarts in a loop): unplug, short test pad
**TP7 (IO0) to ground**, hold the side button, plug in, and flash. Remove the short afterwards.

Later flashes should need no button: the app latches the power pin so it survives the restart into the flashing mode.
That is not proven on hardware yet. If the port vanishes part-way through a flash, hold the button and try again, and
tell me.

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
| `off` | Releases the power latch (run by name only) | The pack switches off, even on USB. The side button turns it back on | Still running: side button held, or D2/D3/R7 |

Things to tell me from the first session, because the firmware depends on them:

1. Did a second flash work without holding the button?
2. The dial test's "steps per click" for each dial.
3. Whether the OLED picture is the right way up, with all four border edges.
4. Whether "USB present" reads 0 when you unplug USB while running on the battery (watch for the OLED staying on; a
   later version shows it on screen).

### Not in the app yet

- Codec ID, tone and the two headset loopbacks, and jack sense.
- Radio ID, test tone, ping between two boards, antenna A/B.

## Base station

To come.
