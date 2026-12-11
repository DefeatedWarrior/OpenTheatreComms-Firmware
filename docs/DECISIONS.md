# Decisions and findings

Newest entries go at the end of each section. Each entry says what was decided or found, why, and what it is based on.
"Netlist" means the net list exported from the board's `.kicad_sch` with `kicad-cli` (the schematic PDFs lose which pin
is on which net, so the pin facts below come from the net lists).

## 1. Where the brief and the board files disagree (2026-11-11)

The board READMEs and schematics win. These are the differences found on the first read-through.

| # | Brief or README says | Schematic / datasheet says | What the firmware does |
|---|---|---|---|
| 1 | Base README: the operator's beltpack plugs into the NANO's USB-C (or USB-A); USB-C is "both the flashing port and where the operator's beltpack plugs in" | ESP32-P4-NANO schematic: the USB-C has 5.1k pull-downs on CC and its data lines go only to a CH343P USB-to-UART bridge on GPIO37/38. The USB-A's data lines go to the P4's high-speed USB pins, and its 5 V comes from a DIO7003 switch whose enable is tied on | **USB host is the USB-A port only.** The operator's beltpack plugs into USB-A with an A-to-C cable. USB-C is flashing and logs only, so both can be in use at once |
| 2 | Brief: jack sense on IO1 "picks between them (check the polarity)" | PJ-320D has no switch contact. IO1 sees the 3.5 mm mic line (sleeve) through 100k with 10n to ground. The mic line is pulled to MICBIAS through 2.2k | Jack sense is an **analogue reading on ADC1 channel 0, and only works with MICBIAS on**. About the bias voltage: nothing plugged in. Lower: an electret mic is loading the line (headset present). About 0 V: a 3-pole plug (sleeve shorted to ground). Thresholds are settings |
| 3 | Brief: DIO5 and TX/RX enable are on the expander, so schedule changes around the slots | Elecrow's module schematic (LR2021_V0.2): module pin 15 "TX/RX_EN" connects to nothing inside the module. The chip's sub-GHz TX and RX pins are direct-tied to ANT_LF through the match, with no RF switch. Chip DIO7 to DIO11 are not brought out. DIO5 is a spare chip IO | **Nothing on the expander has to change per slot.** Both expander pins stay inputs and are never driven. DIO6 (a direct GPIO) is the only interrupt line. No hardware change needed for this |
| 4 | Elecrow spec sheet: "industrial-grade 32 MHz TCXO" | Elecrow's module schematic: Y1 is a 4-pad 32 MHz crystal across XTA/XTB, and the chip's VTCXO/VNTC pin feeds a 120k + 100k NTC thermistor divider | Treat it as a **crystal with NTC temperature sensing, not a TCXO**: do not call the TCXO-mode command. The radio test reports the frequency offset between two boards to confirm |
| 5 | Brief: I2C scan expects 0x18, 0x1A, 0x20, 0x21, 0x28, 0x36, 0x3D | The LP5024 also answers its broadcast address 0x3C (README says so too) | The scan expects 0x3C as well and labels it "LP5024 broadcast". Anything else is a fault |
| 6 | Base README: one radio covers 8 packs with **four channel mixes** on the downlink | Brief: each downlink slot carries that pack's **personal mix** (own voice removed), target 10 to 12 packs | Follow the brief (personal mixes: a shared channel mix would play each talker's own voice back late). Capacity is whatever milestone 2's measured slot time allows; 8 is the first target |
| 7 | Top PCB schematic notes: OLED "address 0x3C", "0.5 mm FPC into a ZIF", dials "PEC12R" | Netlist: OLED D/C# (tail pin 16) is tied to +3V3, so the address is 0x3D. BOM: dials are Alps EC11N1520402 | 0x3D, as the READMEs say. The dial decoder's steps-per-click is a setting, checked in the dial test |
| 8 | Brief: CW test tone at 915 MHz | 915.0 MHz is the lower edge of the 915 to 928 MHz band, and the brief keeps 917 to 928 MHz as the default | Proposed: test tone and ping default to 921.5 MHz, frequency selectable. Waiting for Will's answer |

`top_pcb/README.md` is the build-script README, not a board description like the others. It still holds the light map and
addresses, and the netlist confirms them.

## 2. Hardware facts the firmware depends on (checked against the netlists)

### Beltpack main board

- **Soft power.** LDO enable = side button (through D2) OR PWR_HOLD IO17 (through D3), 100k pull-down. There is no path
  from USB to the enable, so:
  - Plugging in USB does not switch the pack on. It charges while off.
  - A blank module has no firmware to hold IO17, so **the side button must be held for the whole first flash**.
  - IO17 goes high-impedance during any chip reset. The firmware latches the pin (RTC pad hold) so a restart, crash or
    re-flash does not drop power. Not yet proven on hardware.
  - There is no hardware off. If firmware hangs with the latch on, only the watchdog or pulling the pack turns it off.
    The firmware releases the latch after repeated failed boots.
- **Power button read:** main expander P03, low = pressed (through Q2).
- **Charger:** P04 charging, P05 done, both low = active (open-drain, expander pull-ups).
- **USB present:** P06, high = present (33k/100k divider gives about 3.8 V; the expander input is 5 V tolerant).
  Unplugged, the divider fights the expander's internal pull-up and sits near 0.8 V against a 0.99 V low threshold.
  Thin margin: the test reports it, and the firmware also treats "charging" or "charge done" as USB present.
- **I2C:** IO8 SDA, IO9 SCL. Pull-ups are on the top board only, so a main board on its own needs the ESP32's internal
  pull-ups (the test app turns them on).
- **Addresses:** codec 0x1A, LIS3DH 0x18 (SA0 low), MAX17048 0x36, main expander 0x21, top expander 0x20, OLED 0x3D,
  LP5024 0x28 and 0x3C.
- **Gauge:** powered from the cell, so it may not answer with no battery fitted.
- **Codec wiring:**
  - XLR mic: J3 pin 2 through R20 and C29 into LMICN; LMICP is AC-grounded.
  - 3.5 mm mic: sleeve through C37 into RMICN; RMICP is AC-grounded; MICBIAS through 2.2k.
  - XLR earpiece: RSPKOUT to pin 4 (+), LSPKOUT to pin 3 (−), bridged. VDDSPK is 3.3 V (no speaker boost).
  - 3.5 mm earpieces: LHP to tip, RHP to ring 1, each through 100 uF. Ring 2 is ground.
  - Clocks: MCLK IO15, BCLK IO4, FS IO5, IO6 to codec DACIN, IO7 from codec ADCOUT. The ESP32 is the I2S master.
- **Radio:** NSS IO10, MOSI IO11, SCK IO12, MISO IO13 (470 ohm in series on each), BUSY IO14, DIO6 IO21, NRESET IO47
  (100k pull-up), antenna switch IO48 (high = antenna A).
- **Other:** vibration IO18 (high = on), flashlight IO42 (high = on), dials IO38/39 and IO40/41, expander interrupt IO16
  (shared by both expanders, low = active).
- **Free pins:** IO2, IO3, IO45, IO46 (the last three are strapping pins). IO35 to IO37 belong to the module's PSRAM.

### Beltpack top board

- **Expander 0x20:** P00 to P03 talk keys 4 to 1, mirrored: the key the case marks 1 is on P03 (low = pressed; found on
  the first top board, 2026-12-05, when key 1 worked key 4), P04 OLED reset (low = reset), P05 LP5024 EN.
- **LP5024 0x28:** LED4 key 1, LED3 key 2, LED2 status left, LED1 key 3, LED0 key 4, LED5 status right (key lights
  mirrored like the keys, found 2026-12-05). Each is R, G, B
  on consecutive outputs.
- **OLED:** SH1106, I2C, 0x3D, internal charge pump (pump capacitors fitted, VBAT on 3.3 V).
- **Dials:** 10k pull-up, 10k series, 10 nF on each phase; common to ground.

### Base carrier and NANO

- **I2C:** GPIO7 SDA, GPIO8 SCL. ES8311 0x18 (on the NANO, unused), expander 0x21, OLED 0x3C.
- **Expander 0x21:** P00 to P03 talk keys, P04 Menu, P05 Back, P06 dial push (all low = pressed), P07 antenna switch
  (high = A), P10/P11 radio 1 DIO5 and TX/RX_EN (left as inputs), P12 to P17 radios 2 and 3 (unfitted).
- **Radio 1:** NSS 20, SCK 21, MOSI 22, MISO 23, BUSY 5, DIO6 4, NRESET 3. Expander interrupt GPIO26.
- **Dial:** A GPIO24, B GPIO25. These are the P4's default USB-Serial-JTAG pins: the firmware switches them to plain
  GPIO, which turns the P4's built-in USB-JTAG off. Nothing is lost, because the NANO's console is the CH343P on UART0.
- **Lights:** GPIO32 through the 74AHCT1G125 and 33 ohm to LED1; chain order LED1 to LED12.
- **Ethernet (on the NANO):** IP101GRI, RMII on GPIO28 to 31, 34, 35, 49, 50; MDC 31, MDIO 52, PHY reset 51; the PHY
  supplies the 50 MHz clock on GPIO50.
- **Console:** UART0 on GPIO37/38 through the CH343P to the USB-C.

## 3. Engineering decisions

- **2026-11-11. Shared drivers live in `Firmware/components/`.** The brief's layout has `common/` for the protocol
  only. The chip drivers (expander, LED driver, OLED, codec, gauge, accelerometer, radio) are used by both the bring-up
  apps and the real firmware, so they sit in one place and the bring-up tests exercise the code the product runs.
- **2026-11-11. Radio driver:** Semtech's LR20xx driver v2.1.0 (Clear BSD), copied unmodified into
  `components/lr20xx_driver` from `Lora-net/usp` tag v1.3.0 (see its `VENDORED.md`). It compiles cleanly for the
  ESP32-S3. Our own layer supplies SPI, BUSY, reset and the interrupt. There is no standalone Semtech repository.
- **2026-11-11. Radio notes for the layer still to be written** (from Semtech's reference code in the same repository,
  to be confirmed against the LR2021 datasheet):
  - **SPI reads are two steps:** send the command, raise NSS, wait for BUSY to fall, lower NSS, clock out two status
    bytes and then the data. MOSI must be zeros while reading (anything else is taken as a command).
  - **Before every command:** wait for BUSY low. Our layer needs a timeout here so a dead radio is a failed test, not
    a hang.
  - **Reset:** NRESET low for 1 ms. **Wake from sleep:** NSS low for 100 us.
  - **Start-up order Semtech uses:** load the chip's patch (PRAM, required after every reset), regulator mode,
    clock source (theirs is a TCXO; our module is a crystal, so that step is skipped), low-frequency clock, clear
    errors, DIO functions (DIO6 = interrupt for us), front-end calibration, RSSI calibration table.
  - **FLRC has two documented workarounds** in the driver (double-rate sampling after setting the modulation, and
    disabling the IF correlators), and Semtech notes the DC-DC regulator can cost sub-GHz sensitivity: milestone 2
    compares DC-DC with LDO.
- **2026-11-11. Opus:** upstream libopus built from source as a component, fixed point, pinned by version. The same
  code then runs on the ESP32-S3, the ESP32-P4, the host tests and (through cgo) the Go server. Espressif's
  `esp_audio_codec` is a prebuilt binary and cannot run in host tests. CPU load is measured in milestone 1.

- **2026-11-11. ESP-IDF v6.1 (Will's choice), pinned in each project** (`idf_component.yml` and a check in each
  project's `CMakeLists.txt`). Installed at `~/esp/esp-idf-v6.1`, next to the old v5.2.6. The protocol library and the
  chip drivers have no ESP-IDF calls in them, so they also build and run their tests on the Mac
  (`tools/host_test.sh`).
- **2026-11-11. Join authentication uses SipHash-2-4** (128-bit network key, 32-bit tag). It is tiny, has no
  dependencies on the Mac, the ESP32 or in Go, and is strong enough to keep strangers out. AES for audio comes later
  and does not replace it.

- **2026-11-11. Radio settings in the first radio layer** (`components/otc_radio`), all to be revisited with
  milestone 2's measurements:
  - FLRC 1.3 Mb/s, 1.33 MHz bandwidth (2.6 Mb/s from 2026-12-03, below), 3/4 coding, BT 0.5, 16-bit preamble, 32-bit sync word, variable length,
    16-bit CRC. Smallest packet the chip allows is 6 bytes.
  - PA settings from Semtech's reference-board table for 600 to 960 MHz, one row per dBm from -9 to +22. Our module's
    matching differs, so real output power must be measured before it is trusted.
  - PA ramp 48 us (Semtech's default). Their FLRC protocol code uses 272 us "for best sensitivity"; that would cost
    slot time, so it is a milestone 2 experiment, not the default.
  - DC-DC regulator on (as Semtech's board); LDO is a setting.
  - After a packet the chip stays in standby with the crystal running, so the next packet starts sooner.
  - Semtech's RSSI calibration table is not loaded, so absolute RSSI may be a few dB out. Differences are fine.
  - DIO6 carries every interrupt. The bring-up tests take it on a GPIO interrupt and time-stamp it.
- **2026-11-11. Base station builds for both ESP32-P4 revision families.** Chips before revision 3.0 and from 3.0 on
  are not binary compatible in ESP-IDF v6.1. The default build is for 3.0 and later; `sdkconfig.defaults.rev1`
  switches to the older family. Which the NANO has is unknown until it arrives.
- **2026-11-11. USB host library** is `espressif/usb` from Espressif's component registry (it left ESP-IDF itself in
  v6), pinned to `^1.0.0` in `bringup/base_test/main/idf_component.yml`.

- **2026-11-12. Opus build and settings.** libopus 1.6.1 from source, fixed point, working arrays on the stack
  (`VAR_ARRAYS`), so the audio task needs a deep stack: 48 kB for now, to be trimmed to the measured need. Constant bit
  rate so every frame is exactly 60 bytes at 24 kb/s and always fits its slot. Loss recovery (in-band FEC) on, told to
  expect 10 % loss. Measured on the Mac with voice-like test audio: a lost frame rebuilt from the next packet has 7 %
  error, against 74 % when it can only be concealed; codec delay 6.4 ms.
- **2026-11-12. Playout buffer two frames deep by default.** One frame cannot recover a lost frame (the next packet
  has not arrived yet); two can, at the cost of 20 ms. It is a setting (`set depth`), to be judged by ear and by the
  delay budget in `ARCHITECTURE.md`.
- **2026-11-12. Sidetone is the codec chip's analogue bypass path:** no delay, eight 3 dB steps. With the XLR headset
  it drives one side of the bridged earpiece (6 dB quieter than the gain setting says); with the 3.5 mm headset it
  reaches the right ear only. If that is not acceptable on real headsets, the fallback is a short digital path.
- **2026-11-12. Mic bias stays on whichever headset is selected.** It only reaches the 3.5 mm jack (through R32), and
  jack sense reads it, so switching it off for the XLR headset would blind the sensing.
- **2026-11-12. Jack sense thresholds are placeholders** (a mic is present between 150 and 2600 mV) until the bring-up
  `sense` test gives real figures.
- **2026-11-12. Mixing rule:** each talker is heard once per listener, at the loudest level among the channels they
  share, rather than once per shared channel. Otherwise a talker on two channels would be twice as loud to someone
  listening to both.
- **2026-11-12. Layout additions.** `boot/pwr_hold` holds the bootloader hook shared by both beltpack projects
  (ESP-IDF's `BOOTLOADER_EXTRA_COMPONENT_DIRS`), and `components/` holds everything shared between projects.
- **2026-11-12. The 50 to 60 ms delay target looks out of reach with next-frame mixing** (estimate about 73 ms with a
  one-frame playout buffer). The options are in `ARCHITECTURE.md`; to be decided with Will after milestone 2's timing
  measurements.

- **2026-11-20. Pack codec settings changed after measuring on an ESP32-S3** (a LOLIN S3 Pro, same chip and PSRAM as
  the beltpack module; figures in `ARCHITECTURE.md`, "Codec settings"). Complexity 3 at constant rate needed 18 ms
  of a 20 ms frame on average and up to 30 ms, so it cannot work. New defaults: complexity 1, variable rate at
  24 kb/s with every frame capped at the 64-byte slot, loss recovery on, audio up to 6 kHz. Worst frame measured:
  60 % of the time budget. The 6 kHz limit is because Opus 1.6 only sends the recovery copy in wideband from
  complexity 2. Supersedes the 2026-11-12 "constant bit rate" choice. The audio band is something people hear, so
  this was put to Will, who chose 6 kHz with loss recovery (2026-11-20). 8 kHz without it stays available as a
  setting (`set band 8000`, `set fec 0`).
- **2026-11-20. Beltpack flash and cache settings:** quad-speed flash, 32 kB instruction cache, 64 kB data cache
  with 64-byte lines, PSRAM at 80 MHz. About 15 % faster Opus; costs 48 kB of internal RAM to the caches.

- **2026-11-20. Settings storage.** One 32-bit NVS value per setting, key = console name, saved and committed on
  every change (unchanged values are not rewritten). No version number: a setting whose meaning changes gets a new
  key, and a stored value outside the current range falls back to the default. NVS may use the heap while writing;
  that only happens when someone changes a setting, from the console or control task, which is allowed by the
  "no heap during a show" rule's purpose (audio and radio never wait on it). If the NVS partition is unreadable it
  is erased and the defaults used, rather than the pack refusing to start.
- **2026-11-20. Mic gain is kept per headset** (`gain_xlr`, `gain_jack`) rather than "the headset in use", so
  plugging in the other headset brings back its own level.

- **2026-11-20. Server Opus is the system libopus through cgo** (`brew install opus pkg-config`, or `apt install
  libopus-dev pkg-config`), not a Go port: it is the reference implementation and the same version as the firmware's.
  The server encodes at complexity 5, 8 kHz audio, loss recovery on: a PC can afford it, and the packs decode any
  Opus stream whatever settings made it.

- **2026-11-20. Pack frame clock:** a second-order loop on beacon timestamps (phase gain 1/4, rate gain 1/32). Its
  default sync offset is 37 µs: a 16-bit preamble and 32-bit sync word at 1.3 Mb/s (19 µs at 2.6 Mb/s since 2026-12-03). Interrupt latency is added in
  milestone 2. The loop coasts for 25 frames before dropping the lock, and retakes it from any beacon more than
  300 µs out. The radio task runs on core 0 at priority 23 on a 1 MHz hardware timer. **It skips any transmission it
  reaches later than its guard** rather than sending into the next pack's slot.
- **2026-11-20. Flash writes and the radio.** Measured (`ARCHITECTURE.md`, "Frame clock"): an NVS write stops every
  task for up to 35 ms unless flash auto-suspend is on. With it on, the worst case was 37 µs. Auto-suspend is **off
  for now**: ESP-IDF refuses to start on a flash chip not on its list, and Espressif does not fix the flash vendor
  of the WROOM-1-N8R8. The pack logs its flash chip ID at start-up. If the first beltpacks' chip is on the list (GD
  C84016 to C84018 and C84319, some Winbond, XMC and FM parts), turn it on in `beltpack/sdkconfig.defaults`. Each
  new batch of modules then needs that line of the log checked. The LOLIN's GD C84018 is on the list. Either way,
  settings are still saved the moment they change, not deferred to power-off: changes are rare, and the radio skips
  rather than collides. The cost is that one change can lose a frame or two, and a gap in the audio loop.

- **2026-11-20. The link logic is shared C with no radio in it** (`common/pack_link.c`, `common/cell.c`). It hands the
  radio task one step at a time (`radio_op.h`). So the same code runs on the boards, in the Mac tests over a
  simulated air, and later in the PC simulator. The radio driver is left with no protocol decisions to make.
- **2026-11-20. Hop seed from the network and cell IDs** (`otc_hop_seed`). Nothing defined it before. Deriving it
  from beacon fields means one beacon is enough to follow a cell. Keying it with the network key would hide nothing,
  since the hopping can be followed by listening.
- **2026-11-20. Joining:** the join slot is open only while a slot is free. Answers are repeated in 4 beacons. Requests
  back off at random, down to ⅛ per open frame. Pack IDs stick to permanent IDs while the base runs. A slot is freed
  after 5 s of silence. A pack that comes back within that time resumes without joining. With 12 packs switched on
  together, all were in after 1.4 s in simulation. The base does not yet keep pack IDs through its own restart: that
  comes with the base's NVS, in milestone 6.
- **2026-11-20. Antenna diversity as the brief says:** beacons alternate between A and B, and audio uses whichever has
  been stronger recently, averaged over 8 beacons. With one antenna dead, half the beacons are missed, but the frame
  clock coasts through that and no audio is lost.

- **2026-11-20. The pack's radio task** splits each operation into a slow half done ahead of time and one command at
  the moment, and waits on the chip's interrupt line rather than polling it. The chip's start-up times and interrupt
  delay are placeholders until two boards measure them. A radio that is missing or misbehaving is retried and reset
  without touching audio.
- **2026-11-20. A development network until pairing exists:** every pack and test base uses network 1 with a fixed key
  written in `radio.c`. It is not a secret and gives no protection. Pairing (milestone 6) replaces it with a key per
  system.
- **2026-11-20. The earpiece carries the radio by default** (`set loop radio`). With no base in range the pack plays
  silence, plus sidetone. Milestone 1's Opus loopback is still there as `set loop codec`, a test aid that is not kept.
- **2026-11-20. Audio still paced by the codec chip for now.** The radio takes one frame per base frame from a two-deep
  queue. Against a base tens of ppm away, that drops or conceals a frame about every ten minutes. Pacing from the
  frame clock with the drift buffers comes next; this way the link could be finished and tested first.
- **2026-11-20. Test aids for the link without hardware:** a virtual base on the pack's own chip (`radio sim`), and a
  beltpack acting as a base (`radio base`) for testing two packs over the air before the base firmware exists. The
  virtual base is portable C in `common/`, so the Mac tests run it too.

- **2026-12-03. The OLED panel's charge pump:** on the first beltpack the panel answered at 0x3D but stayed dark, with
  3 V on VCC_OLED (tail pin 3) where the pump should make 7 to 8 V. It lit once the SSD1306/SSD1309 pump command
  (0x8D 0x14) was sent as well as the SH1106 one (0xAD 0x8B). So this panel's controller is SSD130x-compatible, whatever
  it was sold as. The driver sends both; an SH1106 ignores the other one. Column offset 0, since an SSD130x has 128
  columns, not 132: with 2 the right edge fell off. The firmware's display code must use 0 too.

- **2026-12-03. First beltpack bring-up** (main 0.1 + top 0.1, module MAC 84:c7:bb:60:07:4c). Passing: chip (N8R8),
  power latch and side button, I2C, both expanders, fuel gauge (3583 mV on the cell), codec, radio (LR2021 01.18,
  patch 22, clean SPI up to 16 MHz), all eight buttons and the interrupt line, both dials, LEDs, OLED (after the
  pump-command fix), tones and the 3.5 mm headset loop. Measured facts the firmware now uses:
  - **Dials:** 2 quarter-steps per click, and **both count down when turned clockwise**: the dial decoder reverses both.
  - **Jack sense:** about 2990 mV unplugged, 1840 to 2010 mV with a headset: threshold 2500 mV.
  - **Radio time on air** (the LR20xx driver's formula, printed by the test, not timed on air): 224 µs for 16 bytes,
    650 µs for 68, 880 µs for 96. Longer than the estimate the slot plan and the simulations used (a 96-byte packet does not fit a 700 µs slot): the slot plan has to be redone from these.
  Open: the accelerometer does not answer (reflow or replace the LIS3DH); the charger reported idle with a cell fitted
  and USB in (solved below); the XLR mic loop was 22 dB short of speech level (no XLR headset was plugged in).
- **2026-12-03. Beltpack firmware on the first beltpack.** Flash chip ID **204017** (XMC, 8 MB): whether ESP-IDF allows
  auto-suspend on it is still to check. The LR2021 starts and scans with no radio errors. Against the virtual base the
  pack locked at once and missed no beacons in 750 frames, but **every join request was skipped, 234 µs late**: the
  join slot opens 400 µs into the frame, and the beacon alone takes most of that on air, leaving no time to read it and
  prepare a reply. Together with the true time on air (about 93 µs + 8.2 µs per byte: 1.3 Mb/s with 3/4 coding is
  0.975 Mb/s of data, which the simulations and slot plan ignored), the slot plan has to be redone. The Opus loop takes
  18.7 % of a core on average and 26 % at worst (encode 3.7 ms average, 5.2 ms worst).

- **2026-12-03. FLRC 2.6 Mb/s, packets capped at 72 bytes, a new slot plan** (Will chose the rate). At 1.3 Mb/s a
  full-size packet is too long for 12 packs a frame. Capping packets at 60 bytes would have fitted 12, but Opus then
  drops its loss-recovery copy: it only sends it when a frame may be 60 bytes or more at 24 kb/s (`test_codec`, cap
  swept 52 to 64: error on a lost frame 6 % at 60 and up, 72 to 75 % below). The choices were 11 packs at 1.3 Mb/s
  with recovery, 12 packs without it, or 2.6 Mb/s. At 2.6 Mb/s:
  - Time on air halves: 342 µs for a 72-byte packet (`otc_airtime_us`, the driver's formula). The default plan fits
    12 packs in 14.5 ms (PROTOCOL.md, "Frame").
  - The cost is range: about 3 dB less sensitivity for the doubled rate. To be measured with two packs.
  - The signal is 2.67 MHz wide, but the channels are still 1.5 MHz apart, so neighbouring channels overlap. One cell
    only uses one channel at a time, so this only matters with two or more bases: see section 4.
  - Packets are capped at 72 bytes in all (8-byte header plus a 64-byte Opus frame), not 96: a control block that does
    not fit beside the audio replaces that frame's audio. This keeps 2.4 ms more of the frame free than 96-byte slots.
    The Opus settings are unchanged (24 kb/s, frames up to 64 bytes, loss recovery on).
  - The simulations, the virtual base and the base's receive windows now use the real time on air and a 19 µs sync
    offset (was 37 µs, the 1.3 Mb/s figure).
  - On the first beltpack against the virtual base: joined in 21 ms, then 2374 frames talking with no uplink skipped,
    no downlink lost and every played frame from the radio. The virtual base sends nothing on air, so 2.6 Mb/s on a
    real link is still to be tried with two packs (BRINGUP.md, "Milestone 2 on two beltpacks").

- **2026-12-03. Crunchy mic audio on the first beltpack: chip gain 0 dB, 8 dB digital boost, a look-ahead limiter.**
  Will heard every digital path crunchy (no Opus, Opus, radio) while the codec chip's analogue sidetone was clean.
  Found by listening tests with Will, one change at a time:
  1. **Converter clipping.** At 30 and 20 dB chip gain speech peaked at full scale. At 8 dB nothing clipped and Will
     heard it clean. `stats` now counts samples at full scale and impossible sample-to-sample jumps (corrupt samples),
     to tell clipping from a digital fault.
  2. **My first limiter clipped.** It cut the gain at the very sample of each peak, so as a syllable grew every new
     peak was pinned to the ceiling: flat-topped waves. A steady-tone test missed it. The limiter now looks ahead
     2 ms and eases the gain down before a peak. On a syllable test (`test_limiter`) distortion went from 0.53 % to
     0.01 %, and the test fails anything over 0.1 %.
  3. **Too much boost.** With 20 dB of digital boost the quiet tail of each word, mostly mic noise and room echo
     (noise floor -65.6 dBFS at 0 dB chip gain), came out gritty. With 8 dB, the total gain Will had heard clean,
     he called it "so much better".
  Defaults: `gain_jack` 0, `boost_jack` 8; the XLR boost stays 0 until an XLR headset is heard. A stored value
  overrides a default. Loudness is the listener's volume; the mic gain only trades headroom against noise.
- **2026-12-03. The codec chip is the I2S clock master**, its PLL fed 10 MHz from the ESP32's LED-PWM timer
  (80 MHz / 8). The ESP32-S3 has no audio PLL: its I2S made 4.096 MHz as 160 MHz / 39.0625, a jittery clock that the
  chip's converters ran from, and the datasheet warns that audio quality suffers without clean, common clocks.
  This was tried while chasing the crunch and turned out not to be its cause, but it is the cleaner design and runs
  as well (20 ms frames to 3 µs, no I2S errors, radio loop clean), so it stays. The bring-up app keeps the old
  clocking (`otc_nau88c22_configure` alone is still slave mode).

- **2026-12-03. Pack audio to 8 kHz at Opus complexity 2** (was 6 kHz at complexity 1; Will's choice after an A/B
  listen: "8khz sound sounds so much better"). Opus only sends the loss-recovery copy in wideband from complexity 2.
  Real speech on the first beltpack: 56 % of the frame on average, worst frame 93 to 104 %, against 35 % and 60 % before.
  The odd long frame is absorbed by the 40 ms I2S buffers (no I2S errors, frames 20.0 ms apart), but there is little
  room left on the audio core for other work: `stats` now counts frames over 20 ms to show any squeeze. If the UI or
  anything else on that core pushes it over, the fallbacks are 8 kHz without recovery at complexity 1, or 6 kHz.

- **2026-12-03. Beltpack UI controls** (Will's choices). Each dial sets the listen level of whichever key of its
  pair was pressed last, starting with keys 1 and 3; the brief gives each dial two keys but not how to pick one.
  The earpiece volume is Menu held while turning either dial; a quick tap of Menu still opens the menu, so a turn
  during the press (or a press over 600 ms) is never a tap. Talk keys always work with the menu open. The menu
  holds the settings a user may need mid-show (volume, sidetone, headset, mic boost, brightness) and an info page;
  codec settings stay on the console. Until the virtual base or a real one sends key profiles, keys are "CH 1" to
  "CH 4" in auto mode. The virtual base (`radio sim`) mirrors calls and talk to every pack, itself included, so one
  pack alone can check the call buzz and lights.
- **2026-12-03. More pack UI** (Will: "start it all"). Key modes per key in the menu (stored on the pack until key
  profiles from the base exist); a lock on Back + Menu held for a second that leaves talk and Reply working; the screen
  and "ready" lights dim after 30 s untouched (a setting, Never allowed); a start-up screen with the version; hours
  of battery left from the fuel gauge's drain rate; "Weak signal" at one bar or less. Three new control messages,
  so the base can name packs, switch talk off, and say who is talking: NAME (0x12) now has a format, TALK_OFF (0x14) and
  TALKERS (0x15) are new (`docs/PROTOCOL.md`). Talkers go as a control message, not in the downlink header, because
  they change only when someone starts or stops and the header has no room to spare at 72 bytes. The virtual base
  sends TALKERS by itself and the others from the console (`radio say`).

- **2026-12-03. The charger did not charge: R5 was not fitted.** The first beltpack's cell is on J11, which has no
  thermistor, so the TP4056's temperature input floated and it held off charging (cell run down to 3564 mV, gauge 1.8 %).
  Will bridged R5: it charges (`battery` shows "charging", the cell rose to 3726 mV at once). Any pack with its cell on
  J11 needs R5; one on the spring pins with the pack's NTC must not have it.

- **2026-12-03. Home screen: tiles with a talk banner** (Will chose it from renders of rows, tiles and a big talk
  screen). Tiles keep every key's level in view, paired as the dials are; the banner gives the big, glanceable "who
  am I talking to" for 1.5 s when something starts, and for the whole of an incoming call.

- **2026-12-03. Packets encrypted and tagged: AES-128-CCM, 4-byte tag** (Will asked for it now). Uplinks and downlinks
  use a per-join session key; beacons carry a SipHash tag with the network key (`docs/PROTOCOL.md`, Security). The tag
  comes out of the 72-byte packet, so audio is capped at 60 bytes instead of 64: exactly 24 kb/s, so Opus still sends
  its loss-recovery copy, and the top bit rate setting is now 24000. AES is written out (FIPS-197) rather than taken
  from mbedTLS so the same code runs in the host tests; it is checked against FIPS-197, RFC 3610 and Python's
  `cryptography`. A 4-byte tag is weak against a patient forger but a forged packet is one frame of noise, and every
  extra byte comes out of the audio.

- **2026-12-03. Setup mode, pairing and factory reset** (Will chose: everything in the portal, a new random password
  each time, a restart into a setup-only mode). Setup mode is a separate start with no audio or radio, so the show
  never shares the CPU or RAM with Wi-Fi, and the "no heap during a show" rule holds; setup mode itself uses the
  heap. The request travels in RTC memory, not flash, and any reset goes back to the show, so a pack can never get
  stuck in setup. The hotspot is WPA2 with a password only the pack's screen shows, which is what guards pairing and
  firmware updates; the network key is never sent back, only a new one once when it is made. The page is at
  10.0.0.1 because 192.168.4.1 does not fit beside the QR code. A firmware update is checked (image checksum,
  project name) and on trial until it has run 10 s in the show, so a broken one rolls back by itself. If a pack is
  restarted into setup within those 10 s, the trial ends and the old firmware comes back: accepted, as it is rare
  and safe. Leaves by itself after 15 min with no phone. The pack's own name shows until the base sends one.
- **2026-12-03. Replayed beacons.** A genuine beacon recorded and played back later would have wound a pack's frame
  counter back into nonces it had already used under its session key. Locked packs now drop a beacon whose frame is
  not the one expected, and a scan that finds the counter behind the session's last sealed frame drops the session
  and joins again (`test_link` `test_replayed_frames`).

- **2026-12-03. Pairing over the air** (Will chose: over the air, with a code on both screens, confirmed on the
  pack). X25519 with a 4-digit code compared by eye, as Bluetooth's numeric comparison does: nothing to type and
  no phone, and a radio in the middle shows up as codes that differ. Four digits give a man in the middle a 1 in
  10 000 chance per attempt, and every attempt needs someone to hold Function on a pack: fine for a theatre. No
  tag on the pairing packets, since the pack has no key yet; the code is the check. SHA-256 and X25519 are written
  out (FIPS 180-4, RFC 7748, TweetNaCl's field arithmetic) so the host tests and the Go server run the same sums.
  X25519 never runs in the radio task (about 110 ms on the S3, measured): hooks hand it to the UI task on the pack
  and a low-priority worker on the test base. A new pairing is used at once: the radio restarts its link on the
  new key, no restart of the pack. Pairing leaves the network meanwhile, so it is in the menu, not on a button.
- **2026-12-03. `press` console command.** Works the buttons and dials from USB, so menu flows such as pairing can
  be tried end to end by a script. A test aid like `radio talk`; anyone with the USB cable can already erase the
  pack.

- **2026-12-04. Switching off before the cell is flat.** The brief asks for a clean switch-off before cutoff. The
  3.3 V regulator (TLV75733) is fed from the cell through a P-FET, so below about 3.4 V its output starts to sag and
  the cell's protection cuts far lower; the pack switches itself off when the gauge reads under 3.30 V for 10 s
  without a break. The 10 s ride out the dips of radio transmit bursts. Never on USB power. A reading under 2.5 V is
  taken as a gauge fault and ignored, so a faulty gauge can never end a show. The threshold is a setting (`off_mv`,
  3.00 to 3.60 V) as the brief wants thresholds adjustable; to be checked against a real cell's discharge curve.
- **2026-12-04. Maintenance mode at switch-on.** The brief's "boot with a button held" is Menu held while switching
  on, for a second: Back already leaves setup mode, Function is Reply, and a talk key held at switch-on is too
  easy by accident. A buzz says it worked. It is the same setup mode as Menu > Setup mode.

- **2026-12-04. Base and server: one UDP datagram per cell per frame.** The base forwards the uplinks it heard as they
  are (the pack's own Opus frame, keys, calls, battery, signal) and gets each pack's downlink back in one datagram
  for the next frame, so the server needs no clock of its own and a base needs no codec in networked mode. UDP, not
  TCP: a late frame is worth nothing, and nothing is resent, as on air. The server waits up to 6 ms for every live
  base so that bases in one show are mixed together; with the 2 ms mix gap and the next frame's downlink slots
  that keeps a mix inside the 20 ms it has. Reply goes to the pack that last called; a call shows for 0.5 s after
  the double-tap so a lost downlink does not hide it. Listen levels (up) and talkers (down) ride in every datagram as
  state rather than as acknowledged messages: 6 bytes a pack, and a lost datagram is put right by the next one.
  Names and key profiles come with the configuration.
- **2026-12-04. Pack set-up lives on the server, keyed by permanent ID.** A pack's name and key profile are set on
  the server's page and kept in one JSON file there, under the pack's MAC address: pack IDs are handed out afresh at
  every join, and a show's set-up belongs with the show rather than spread over the packs. The server applies a
  profile in its own mix at once, so there is nothing to acknowledge; names reach the packs through their base, sent
  whole once a second. A spare pack swapped in has another MAC, so it is given the same settings on the page. The web
  handler never touches the engine: changes go to the network goroutine through a channel and run between frames.
- **2026-12-04. Key profiles reach the pack as one byte per key.** KEY_PROFILE (0x10) is 4 bytes: channel in bits 0–3,
  talks (bit 4), listens (bit 5). It fits any control block, and the server's Config datagram carries the same bytes,
  so a base passes them on without knowing what they mean. A key that does neither has no channel, so no separate
  "unused" mark is needed. The pack keeps the last profile in NVS (the brief: "pushed to packs and saved in their
  NVS"), writing only when it changes, since a base gives it again at every join. On the pack, a key that may not
  talk is treated as Off for talking and calling, which keeps its light from claiming a talk the server would not mix;
  a key that does not listen shows no level and its dial skips it, since its level would change nothing. Pressing a
  listen-only key says "Listen only" for 2 s, as a locked pack says "Locked". These pack behaviours are my reading of
  the brief, for Will to change.
- **2026-12-05. Releases carry the hardware test apps, and the browser flasher runs them.** Each release builds
  `bringup/beltpack_test` and `bringup/base_test` as full images beside the firmware, and `flasher.json` lists them,
  so a board can be checked without ESP-IDF: the flasher installs a test app and runs its menu in a console on the
  page over Web Serial. The page opens the port with the reset lines released, so connecting doesn't restart the
  board, and ends each command with a carriage return, as a terminal does. The base test is built twice, because an
  ESP32-P4 before revision 3.0 can't run firmware built for later chips: once with ESP-IDF 6.1's default minimum,
  revision 3.1, and once for revisions 0.x and 1.x. A revision 3.0 chip runs neither and needs its own build.
- **2026-12-05. The radio's preparation is too slow for the frame (found on the first test base).** A beltpack as
  a test base (`radio base`, SPI at 4 MHz) dropped every beacon: 50 skips a second, all of them sends, so no pack
  could have joined it. Preparing a send (frequency, packet length, FIFO clear and write, reading the interrupt
  flags: six SPI transactions) took up to 425 us; preparing a listen took up to 279 us. A send gets 340 us
  (`PREP_LEAD_US` less `TX_START_US`) and is dropped more than 30 us late. Listens that follow another operation
  closely have less: the slot 0 uplink window opens about 200 us after the join window closes, and a pack's slot 0
  uplink follows its beacon just as closely. The `radio` status now shows how many skips were sends and the longest
  preparation of each kind. Ways out, not yet chosen: skip commands whose values have not changed (the frequency
  only changes between frames), a faster SPI clock once the bring-up test has shown a clean one, a longer lead, and
  more room around the join slot in the layout.
- **2026-12-05. The radio's timing, measured on a beltpack and fixed.** Four changes, each measured on the test base:
  1. **Only what has changed is sent.** After an operation that ends normally the chip is in standby with both FIFOs
     empty and no flags pending, so the next sends only a new frequency (once a frame), a new packet length and the
     packet. Anything else (a skip, a failed command, a packet cut off or damaged) starts the next from scratch.
     Preparing a listen now takes up to 35 us and a send up to 240 us; from scratch, up to 380 us.
  2. **SPI at 12 MHz,** a step below the 16 MHz both packs read cleanly in the bring-up test. A transaction costs 30
     to 50 us whatever the clock (driver overhead and BUSY), so the clock gained less than the command count did.
  3. **Semtech's FLRC double-rate sampling is off at 2.6 Mb/s.** Their driver documents it for 2.05 Mb/s and below.
     Turned on at 2.6 Mb/s it slowed every packet to 1.625 Mb/s: 40 more bytes took 262 us on air, not 164. Off, they
     take 164 us, so `otc_airtime_us` now matches the air. Packs and bases need firmware from the same side of this.
  4. **The chip's start-up**, from standby with the crystal running, FLRC 2.6 Mb/s, +10 dBm, timed by polling the
     chip's mode: SetTx takes 35 us to send, the chip enters TX about 155 us later and ramps for 48 us, so the first
     bit leaves about 220 us after the task acts (`TX_START_US`, was 60). The chip reports the end 266 to 274 us after
     SetTx plus the airtime; the test base's `radio` shows this. It enters RX about 120 us after SetRx, so it listens
     about 160 us after the task acts (`RX_START_US`, was 30). Starting the synthesizer early (FS mode) saved only
     30 us, so it is not used. `PREP_LEAD_US` is now 650.

  With these the slot plan's beacon period grows from 700 to 900 us, since a pack reads the beacon, prepares its join
  request and needs 220 us to start sending it. The join slot grows from 300 to 400 us, since the base's receiver
  needs 160 us to start before uplink slot 0. The test base now sends every beacon: over a minute, no skips, no
  unfinished packets, no radio errors, latest wake 34 us. Before the join slot grew, a listen was skipped about once
  in 1,000 frames, when the task started about 230 us late after a send; the wider slot absorbs it. If the cause is
  flash cache misses, as it seems, moving the radio path into internal RAM would remove it. Still to measure with
  two packs: the sync interrupt's delay (`SYNC_IRQ_US`, a guess), and `TX_START_US` to a few us. The test base shows
  where packs' packets arrive against where it expects them, which is twice the error. Neighbouring slots at full
  size don't fit these timings: see section 4.
- **2026-12-05. The press that switches a pack on is ignored.** The side button is first read about 1.7 s after the
  press that switched the pack on. A press still held then was counted from that moment: held 1.5 s longer, it buzzed
  and switched the pack off when let go; let go within 0.6 s, it was a tap and lit the flashlight. Now nothing counts
  until the button has been let go once (`button_poll`, `main.c`). Found while looking into packs that often failed
  to show up on USB: USB does not hold the regulator on (section 2), so a pack switched off this way left USB too.
  The power latch was not at fault: the bootloader raises PWR_HOLD before it loads the app (`boot/pwr_hold`), so the
  press only has to last until then.
- **2026-12-05. Two packs join: the radio path in internal RAM, SPI without DMA, the send start measured.** With a
  second pack as the test base, no join request was heard. A join is the frame's tightest moment: from the beacon's
  sync word the pack had 660 us to read the beacon out, run the link logic, prepare the request and give SetTx.
  Timed on the pack, it was ready 227 us late (430 at worst), so the requests were skipped. Four changes, each
  measured:
  1. **The radio's path runs from internal RAM.** From flash it shared the 32 KB instruction cache with the audio
     core's Opus and came in cold every frame: the link logic alone took 170 to 200 us, and takes 24 us from internal
     RAM. `beltpack/main/linker.lf` places the radio task, the link logic it calls, the LR20xx driver and its HAL
     there, and `sdkconfig.defaults` FreeRTOS (in flash by default in ESP-IDF 6.1), the SPI master and the GPIO
     calls. It costs about 41 KB of internal RAM. Setup mode (Wi-Fi and the web server) now starts with 46 KB free,
     was 90 KB; a phone has not been connected to it since.
  2. **SPI without DMA.** ESP-IDF's DMA added about 8 us to every transaction, and reading a beacon out takes five.
     Without it the S3's SPI unit moves at most 64 bytes at a time, so the HAL sends longer transfers in pieces while
     NSS stays low. Reading a beacon out now takes 113 us of SPI, was 151; preparing the request 49, was 64.
  3. **The radio task no longer measures its own stack.** It did every 16 operations, for the status, and that reads
     the stack byte by byte: about 100 us, enough on its own to make a request late. The console's `radio` measures
     it instead.
  4. **The send start, measured with two packs: `TX_START_US` 180, was 220.** With the requests on time, the test
     base (its windows widened to ±300 us by a temporary command) heard them 80 us early: twice a 40 us error, once
     in the beacon the pack aligns to and once in its own packet. Only the send start can be that far out. The chip's
     sync interrupt comes after the sync word and the 16-bit header, at least 8 us, so `SYNC_IRQ_US` (10) can be at
     most a couple of us too long, and the preamble and sync word cannot take less than the 19 us counted for them.
     Two packs show only the sum of these; a scope on DIO6 would split it. The shorter start also gives a join
     request 40 us more: it is now ready about 75 us early at worst.

  With these the second pack joined at its first request and kept the link, the packs side by side: over 95 s, 5,580
  uplinks and none skipped, no beacon or downlink lost. The base missed one uplink, at the join, and heard the rest
  between −3 and +10 us from where it expected them (±40 us is allowed). The pack joined again 1.8 s after leaving
  setup mode. About 8 minutes in, the test base's USB stopped carrying data while its radio ran on, and esptool could
  not reach it either: not yet explained.

- **2026-12-05. Wider slots: 10 packs a cell** (Will chose). The 480 us slots fitted one pack, not neighbours: after a
  342 us uplink the base must read the packet and start its receiver again (160 us), and a downlink takes about 850 us
  from the send command to the chip reporting it done. Of the options (every other slot, 6 a cell; the receiver left
  running across the uplinks, untested; wider slots; a lower Opus rate) Will took wider slots, with a lower rate to be
  judged by ear first. Uplinks are now 720 us and downlinks 860 us: 10 packs in 19.1 ms with the 2 ms mix gap, the last
  pack's downlink about 450 us before it prepares for the next beacon. At 16 kb/s the slots would fit 11, at 12 kb/s
  about 12 (estimates from the shorter packets). The slot times travel in the beacon, so the packs follow any change.
  On the two packs: joined at the first request; over 27 s 1,370 uplinks, none skipped, no beacon or downlink lost,
  arrivals -3..+4 us. Neighbouring uplinks need a third pack to test.

- **2026-12-07. A stuck task restarts the pack.** The task watchdog used to log only, so a hung task left a pack
  latched on and silent until someone pulled it. It now restarts the pack (3 s timeout). The radio and audio tasks
  stay free of watchdog calls, whose code is in flash: the control loop feeds the watchdog only while their loop
  counters move, and records which one stopped. Restarts after a crash, watchdog or brownout are counted in NVS
  (`faults`, and the setup page), so a failure in a show can be explained afterwards; the 07:4C switch-offs will
  show as brownouts there if a USB dip is the cause. A top board or gauge that did not answer at switch-on is
  looked for again every second. Built, not yet run on a pack.

- **2026-12-12. New button jobs, a first-run screen, a hidden game** (Will asked). The buttons keep their printed names
  and places. Menu opens the menu and goes back a step inside it; Back picks (held, confirms); Fn is a Shift: with a
  dial the volume, with Menu the lock, alone Reply. Reply waits 0.3 s, so a Shift combination never opens the mic;
  once started it lasts until Fn is let go. Pairing screens and setup mode follow (Menu cancels, Back held accepts).
  A pack with no pairing and no first-run answer in NVS (new, or factory reset) starts on a choice of Pair to base,
  Web setup or Skip. Setup mode's page can restart the pack straight into pairing (an RTC flag, like setup mode's).
  The hidden game runs in the UI tick with its state in `otc_ui_t`: no memory, no extra task, and the talk keys are
  handled before it, as on every screen. A side-scrolling runner came first and was swapped the same day for Cable
  Run, a grid game steered by the dials: it moves one square at a time, so the screen's 10 frames a second (the I2C
  limit) looks smooth where scrolling looked jerky.
- **2026-12-12. The Back button is now called Enter** (Will asked), everywhere: the screens, the console's `press
  enter`, the pin name (`BP_MAIN_BTN_ENTER`), the bring-up test and the docs. Menu stays Menu; Fn is the
  second-function (Shift) key.

## 4. Waiting on Will

1. Radio channel plan and default power: proceeding with 7 channels (918.0 to 927.0 MHz, 1.5 MHz apart) and +10 dBm
   unless Will objects. The 2025 class licence text still has to be read before this is fixed. At 2.6 Mb/s each signal
   is 2.67 MHz wide, so 1.5 MHz spacing overlaps neighbouring channels. Harmless with one base. With several, the
   choice is about 4 channels 2.75 MHz apart (918.4 to 926.65 MHz) or 7 overlapping ones: to decide before milestone 8.
2. Test tone frequency: proceeding with 921.5 MHz, selectable (section 1 row 8).
3. (Chosen 2026-12-05: wider slots, see section 3.)
