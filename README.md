<div align="center">

# OpenTheatreComms Firmware

### An open, full-duplex wireless intercom for theatre crews

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v6.1-blue.svg)](https://github.com/espressif/esp-idf/releases/tag/v6.1)
[![Platform](https://img.shields.io/badge/Platform-ESP32--S3%20%7C%20ESP32--P4%20%7C%20Linux-green.svg)](#-the-three-parts)
[![Tests](https://github.com/DefeatedWarrior/OpenTheatreComms-Firmware/actions/workflows/tests.yml/badge.svg)](https://github.com/DefeatedWarrior/OpenTheatreComms-Firmware/actions/workflows/tests.yml)
[![Build](https://github.com/DefeatedWarrior/OpenTheatreComms-Firmware/actions/workflows/build.yml/badge.svg)](https://github.com/DefeatedWarrior/OpenTheatreComms-Firmware/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/DefeatedWarrior/OpenTheatreComms-Firmware?include_prereleases&sort=semver)](https://github.com/DefeatedWarrior/OpenTheatreComms-Firmware/releases)
[![Status](https://img.shields.io/badge/Status-Bring--up-orange.svg)](#-status)

**Beltpacks · base stations · a mixer server** — everyone on a channel talks and hears at once, hands free, on 917–928 MHz.

[**Install in your browser**](https://defeatedwarrior.github.io/flasher.html#beltpack) ·
[Test a board](https://defeatedwarrior.github.io/flasher.html#beltpack-test) ·
[Hardware](https://github.com/DefeatedWarrior/OpenTheatreComms-Beltpack) ·
[Using it](docs/OPERATING.md) ·
[How it works](docs/ARCHITECTURE.md) ·
[Project page](https://defeatedwarrior.github.io/projects/opentheatrecomms-beltpack.html)

</div>

---

## 📖 Contents

- [What it is](#-what-it-is)
- [The three parts](#-the-three-parts)
- [What the beltpack does](#-what-the-beltpack-does)
- [Status](#-status)
- [Install from your browser](#-install-from-your-browser)
- [Build from source](#-build-from-source)
- [Try the mixer server without boards](#-try-the-mixer-server-without-boards)
- [Repository layout](#-repository-layout)
- [Documentation](#-documentation)
- [Making a release](#-making-a-release)
- [Licence](#-licence)

## 🎭 What it is

OpenTheatreComms is a DIY wireless intercom for stage managers, operators and crew, in the spirit of the Hollyland
Solidcom M1 and Clear-Com FreeSpeak II. Everyone wears a **beltpack** with a headset. Packs talk over the air to a
**base station**, which hands their audio to a **mixer server** on the show network; the server makes every listener
their own mix, without their own voice in it, and sends it back. Channels, talk keys, calls and listen levels work the
way a theatre expects: a key per channel, tap to latch, hold to talk, double-tap to call.

This repository is the firmware and software for all three. The boards, the case and the CAD are in
[OpenTheatreComms-Beltpack](https://github.com/DefeatedWarrior/OpenTheatreComms-Beltpack).

## 🧩 The three parts

```mermaid
flowchart LR
    subgraph cell["One radio cell · 20 ms TDMA frame · new channel every frame"]
        P1["Beltpack<br/>ESP32-S3 + LR2021"]
        P2["Beltpack"]
        P3["Beltpack"]
        B["Base station<br/>ESP32-P4 + LR2021"]
        P1 <-->|"FLRC 2.6 Mb/s"| B
        P2 <--> B
        P3 <--> B
    end
    B <-->|"UDP · one datagram per frame"| S["Mixer server<br/>Go · Linux PC"]
    S --- W["Web page<br/>names · keys · meters"]
```

| Part | Hardware | Job |
|---|---|---|
| **Beltpack** | ESP32-S3, Semtech LR2021, NAU88C22 codec, OLED, four keys, two dials | A person's station: headset mic and earpiece, talk keys, listen levels, display and lights |
| **Base station** | ESP32-P4-NANO, LR2021, Ethernet (PoE) | Keeps the frame clock and bridges the radio cell to the show network. Can mix a small show alone |
| **Mixer server** | Any Linux PC or Mac, Go | Decodes every pack, mixes each listener's mix-minus, owns the set-up and serves the web page |

**On the air:** the LR2021 in FLRC mode at 2.6 Mb/s, hopping across 917–928 MHz every 20 ms frame
(`beacon · join · an uplink per pack · mix gap · a downlink per pack`). The default plan fits 10 packs in 19.1 ms,
with a 2 ms gap to mix. Audio is 16 kHz Opus, one 20 ms frame per packet, never resent; control messages ride in
the same packets and are repeated until acknowledged. Every packet carries a tag from the network key, so strangers
can't join. The details are in [PROTOCOL.md](docs/PROTOCOL.md).

## 🎧 What the beltpack does

All of this is in the firmware today; [Status](#-status) says how much of it has been checked on a real pack.

- ✅ **Four talk keys**, each Latch, Hold or Auto (tap latches, hold is momentary); a **double-tap calls** the people on
  that channel, who see a flashing key, feel three buzzes and read your name
- ✅ **Reply**: hold Function to talk straight back to whoever called you last
- ✅ **Two dials** for each key's listen level, and Menu + dial for earpiece volume
- ✅ **OLED** with a tile per key (channel, level, talking), banners for talk and calls, and who is talking
- ✅ **RGB key and status lights**, vibration for calls, a flashlight, dimming after a while untouched
- ✅ **Headsets**: XLR-4 or 3.5 mm, detected automatically, with sidetone and mic boost per headset
- ✅ **Pairing over the air**: pick "Pair to base" and compare a 4-digit code on both screens (X25519, like Bluetooth's
  numeric comparison)
- ✅ **Setup mode** from a phone: scan the QR code on the screen to set the name and every setting, pair by hand, check
  the status and **update the firmware** (two app slots with rollback)
- ✅ **Battery guard**: below 3.30 V for 10 s the pack saves its settings and switches itself off cleanly
- ✅ Settings in NVS, kept through power-off and updates; a serial console for testing every part

The mixer server already runs: per-frame mix-minus for every pack (12 packs with 4 talking take 1.2 ms a frame on a
Mac), calls, Reply and talk lights, a live web page with meters, battery and signal per pack, and each pack's name and
key profile set on that page and kept by its permanent ID.

## 📍 Status

**Bring-up.** The first beltpack was assembled on 2026-12-03.

| Part | State |
|---|---|
| Beltpack firmware | Runs on the pack: audio, UI, setup mode, pairing, and the radio task against a virtual base. The radio link between two boards is being measured (milestone 2) |
| Link layer (`common/`) | Tested on the Mac through a simulated air: 10 packs join in 1.4 s, the link rides out 25 % loss and a base restart |
| Base station firmware | The cell logic is written and tested on the Mac; the ESP32-P4 app is not started. Until then a beltpack can act as a test base (`radio base`) |
| Mixer server | Runs; tested end to end against a simulated base on the loopback, at 0 and 10 % loss. No base firmware speaks to it yet |
| Hardware | All six boards routed and DRC-clean: see [OpenTheatreComms-Beltpack](https://github.com/DefeatedWarrior/OpenTheatreComms-Beltpack) |

| Milestone | |
|---|---|
| 1. Audio loop on a beltpack: mic → Opus → earpiece, sidetone, both headsets | ✅ Runs on the pack |
| 2. Radio link between two boards | 🔧 In progress |
| 3. One base, two packs, one channel, standalone | ⏳ |
| 4. Channels and controls: key profiles from the web page, labels, calls, Reply, levels | 🔧 In progress |
| 5. The PC server mode, base as relay, programme feed | 🔧 Server built |
| 6. Power and polish: battery, charging, auto power-off, OTA, NVS, pairing | 🔧 Mostly built |

What has run on hardware and what has only been tested on the Mac is tracked part by part in
[ARCHITECTURE.md](docs/ARCHITECTURE.md#where-the-code-is); the bench checks still to do are in
[BRINGUP.md](docs/BRINGUP.md).

Features planned after the core system, from configuring everything at the base to pack keys that trigger QLab
or Companion over OSC, are in [ROADMAP.md](docs/ROADMAP.md).

## 🌐 Install from your browser

The [flasher](https://defeatedwarrior.github.io/flasher.html#beltpack) installs the latest release over USB from Chrome
or Edge on a computer; there is nothing to install first.

1. Switch the pack on and plug it into the computer with a USB-C cable that carries data.
2. Pick the board, click **Install** and choose the pack's port.

> [!WARNING]
> Installing from the browser **wipes the pack**: its name, settings and network pairing. To update a pack and keep
> them, use setup mode instead: **Menu → Setup mode**, then **Firmware update** with the release's `-ota.bin` file.

A board that has never been flashed needs its side button held while it is plugged in and flashed, because the
regulator only stays on while the button or the firmware holds it; if no port appears, short test pad **TP7 (IO0)**
to ground as well. See [BRINGUP.md](docs/BRINGUP.md#first-flash-of-a-new-board).

The same page has the [**hardware tests**](https://defeatedwarrior.github.io/flasher.html#beltpack-test), for a newly
built or repaired beltpack or base station: it installs the board's test app and runs its tests in a console on
the page, part by part, and saves the log. See [BRINGUP.md](docs/BRINGUP.md#from-the-browser-with-no-esp-idf).

## 🛠 Build from source

You need [ESP-IDF v6.1](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/get-started/) for the boards, and
CMake, Ninja, a C compiler, Go 1.24+, libopus and pkg-config for the tests and the server
(`brew install cmake ninja go opus pkg-config`; on Debian or Ubuntu,
`apt install cmake ninja-build clang libopus-dev pkg-config` and Go from [go.dev](https://go.dev/dl/)).

```bash
git clone https://github.com/DefeatedWarrior/OpenTheatreComms-Firmware.git
cd OpenTheatreComms-Firmware
```

Every test that runs on a computer, no boards needed (the C libraries with the address and undefined-behaviour
sanitizers, then the Go server):

```bash
tools/host_test.sh
```

The beltpack firmware, flashed over USB:

```bash
. ~/esp/esp-idf-v6.1/export.sh
cd beltpack
idf.py -p /dev/cu.usbmodemXXXX build flash monitor
```

The board test apps are in `bringup/` (`beltpack_test` for the pack, `base_test` for the base), and
[BRINGUP.md](docs/BRINGUP.md) walks through each test, what it should show and what a failure usually means.

## 🖥 Try the mixer server without boards

```bash
cd server
go run ./cmd/otc-server
```

and in a second terminal, a simulated base with six packs talking in turn, 5 % of their uplinks lost:

```bash
go run ./cmd/otc-sim -packs 6 -seconds 20 -loss 5
```

Then open **http://localhost:8080**: a card per pack with its talk keys, levels, a voice meter, battery and signal,
and **Edit** to give it a name and set each key's channel and whether it talks and listens.

## 🗂 Repository layout

| Folder | What |
|---|---|
| [`beltpack/`](beltpack) | The beltpack application: audio, radio task, UI, settings, setup mode, pairing, power, console |
| [`common/`](common) | Portable C shared by pack and base: packet formats, hopping, join authentication, control retries, the link logic for both ends, a simulated air and a virtual base |
| [`components/`](components) | `otc_audio` (Opus, playout and drift buffers, mixer), `otc_ui` (keys, dials, menu, screens, lights), `otc_drivers` (expander, LED driver, gauge, OLED, codec), `otc_settings`, `otc_radio`, `otc_esp`, plus libopus 1.6.1 and Semtech's LR20xx driver, unmodified |
| [`server/`](server) | The Go mixer server: wire format, mixer, Opus, frame engine, network loop, web page, a simulated base |
| [`bringup/`](bringup) | Board test apps for the beltpack and the base |
| [`boot/`](boot) | Bootloader hook that holds the pack's power on from the first instant |
| [`docs/`](docs) | Operating guide, architecture, protocol, bring-up guide and the decision log |
| [`tools/`](tools) | `host_test.sh` (every computer-side test), `release.sh`, test-vector and console helpers |

The portable parts (`common/`, `otc_audio`, `otc_ui`, `otc_drivers`, `otc_settings`) never touch ESP-IDF, so they are
unit-tested on a computer; the Go server is checked against test vectors the C code writes, so the two can't drift
apart.

## 📚 Documentation

| Document | For |
|---|---|
| [OPERATING.md](docs/OPERATING.md) | Using the system during a show: controls, menu, pairing, setup mode, screen, lights, the server |
| [ARCHITECTURE.md](docs/ARCHITECTURE.md) | How it works and where each part lives in the code, with the state of each |
| [PROTOCOL.md](docs/PROTOCOL.md) | The radio frame, packet formats, joining, pairing, control messages, base-to-server datagrams |
| [BRINGUP.md](docs/BRINGUP.md) | Testing a new board part by part, from the browser or a terminal |
| [DECISIONS.md](docs/DECISIONS.md) | Why things are the way they are, dated |
| [ROADMAP.md](docs/ROADMAP.md) | Features planned after the core system |

## 🚀 Making a release

1. Make sure `main` builds and the tests pass (the **Build** and **Tests** workflows).
2. Tag it and push the tag:

   ```bash
   git tag v0.2.0
   git push origin v0.2.0
   ```

The **Release** workflow builds the beltpack and the hardware test apps with that version and publishes a GitHub
Release with their full images, the beltpack's update file, `flasher.json` and checksums. Versions before 1.0 are
marked as pre-releases. The [flasher](https://defeatedwarrior.github.io/flasher.html#beltpack) picks the new release
up within a few hours, or at once when its "OpenTheatreComms firmware" workflow is run by hand. `tools/release.sh`
makes the same files locally.

## ⚖️ Licence

The firmware and server are [MIT](LICENSE). Bundled third-party code keeps its own licence:
[libopus](components/opus/COPYING) (BSD, Xiph.Org and others) and Semtech's
[LR20xx driver](components/lr20xx_driver/LICENSE.txt) (The Clear BSD License). Components fetched from Espressif's
registry at build time are under their own licences.

The radio settings are for Australia's LIPD class licence (915–928 MHz). Check what your country allows before
transmitting.
