# Roadmap

Features Will wants after the core system works. Most need the base station firmware first (README, "Status"), which
is still the main piece of work. The core milestones still to come (FIRMWARE_BRIEF.md) are in the last section. Nothing
here is designed yet. Each goal gets an entry in DECISIONS.md when it is designed, and moves into ARCHITECTURE.md when
it is built.

Suggested order: configuration from the base, then OSC and Companion, then cue lights and screen messages, then roles.

## Set-up

- **Everything configured from the base station.** Channels, key profiles, labels, names, levels, pairing and every
  pack setting, from the base's web page (or the server's when it runs the show), so a show is set up from one laptop
  and setup mode on each pack is only for first pairing and recovery.
- **Roles instead of pack numbers.** Any pack picked up can be given a role ("LX op", "Fly") from its menu or the web
  page; the role's channels, labels, keys and levels follow it, so a spare replaces a dead pack mid-show in seconds.
- **Show presets.** The whole configuration (channels, labels, roles, levels) saved and loaded as a file, to change
  between shows or venues at once.
- **Updating every pack from the base.** One firmware update sent to all packs over the air from the base, instead of
  each pack in setup mode.

## Show control

- **Pack keys trigger other gear.** A key can send OSC (and later MIDI) through the base or server: a GO for QLab or
  Eos, a Companion button, anything that listens.
- **A Bitfocus Companion module** on top of OSC, both ways: packs press Companion buttons, and Companion (or a Stream
  Deck) sends cue lights and messages to packs.
- **MIDI and an HTTP API** alongside OSC.
- **Cue lights on the packs.** The stage manager sends "standby" to chosen packs: they buzz and flash, the operator
  acknowledges with a key, and the stage manager sees who has. "Go" flashes and buzzes. Driven by hand, or by OSC from
  QLab or Eos cues.
- **Text messages on the screen.** "Hold", "5 minutes", "Fly 12 next" to one pack, a group or everyone, without taking
  a talk channel.

## Talking

- **All-call override.** A key on the stage manager's pack talks to every pack and ducks the other channels, for holds
  and emergencies.
- **Private calls.** Two packs talk to each other without taking a channel.
- **Programme feed and paging.** A show-relay feed to packs (milestone 5), and paging out to backstage speakers.

## Watching the system

- **Pack dashboard with alerts.** Battery, signal and dropouts for every pack, with a warning to the stage manager
  before a pack goes flat.
- **Find my pack.** Make a lost pack buzz and flash, with a rough distance from the base by signal strength.
- **Show log.** Dropouts, low batteries and calls with times, for show reports.

## Connecting to other comms

- **Wired comms bridge** through the XLR carrier board: 4-wire first, then 2-wire partyline (Clear-Com or RTS) beside
  existing wired stations.
- **Dante/AES67 bridging** (milestone 9).

## Audio and comfort

- **Hearing protection.** A limiter in the earpiece path, so nothing reaches the ear above a set level.
- **Noise reduction** on the mic for loud backstage areas.
- **Encrypted audio.** Packets carry a tag so strangers can't inject audio, but audio that is not encrypted can be heard
  by anyone with an SDR. Encrypt it with the network key.

## Hardware already drawn

- **Charging dock.** The dock contact board exists: the pack reports its charge to the base while docked, and the
  dashboard shows which docked packs are full.

## Core milestones still to come (FIRMWARE_BRIEF.md)

3. One base, two packs, one channel, standalone.
5. The PC server mode, base as relay, programme feed.
7. Capacity: as many packs per cell as the slot plan allows (10 with today's slots).
8. Second base and handover.
9. Redundancy and AES67.
