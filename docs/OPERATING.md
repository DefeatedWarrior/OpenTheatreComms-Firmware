# Operating

How to use the system during a show. Grows as each part is built; today it covers the beltpack.

## Beltpack

### Controls

| Control | What it does |
|---|---|
| Talk keys 1 to 4 | Talk on that key's channel. Tap: stays on (tap again to stop). Hold: talks while held. Double-tap: calls the people on that channel. They work at any time, menu open or not |
| Left dial | Listen level (0 to 15) of key 1 or key 2, whichever was pressed last (key 1 at power-on; a key that does not listen is passed by) |
| Right dial | The same for keys 3 and 4 (key 3 at power-on) |
| Menu | Open the menu. In the menu: back a step (closing it from the top list) |
| Enter | In the menu: pick. Held on a confirm page: go ahead. At home: forget the last caller |
| Fn | A second-function key, like Shift, used with another control: |
| Fn held while turning either dial | Earpiece volume (at home or in the menu) |
| Fn and Menu, held together for a second | Lock or unlock. Locked, the dials, Menu and Enter do nothing (a padlock shows); talk keys and Reply still work |
| Fn held on its own | Talk back to whoever last called you (Reply). It starts after 0.3 s, so a Shift combination never opens your mic |
| Side button | Press: on. Then tap: flashlight. Hold 1.5 s until it buzzes, then let go: off. The press that switches it on does neither, however long it is held |
| Menu, held while switching on | Start in setup mode (below): keep holding Menu until it buzzes, about a second |

A corner triangle on a key's tile shows which key each dial sets. Turning a dial shows the level on the bottom line
and outlines that key's tile; holding Fn and turning shows the volume across the screen.

The button called Back before 12 December 2026 is now **Enter**; Menu is still Menu, and Fn is the second-function key.

Each key's channel, and whether it talks and listens there, comes from the base (set on the server's page); until a
pack is given its keys, key 1 is channel 1 and so on, talking and listening. A key that only listens shows its level
and lights green when someone talks there, but never talks or calls: pressing it says "Listen only". A key that only
talks shows no level, and its dial passes it by. A key with no channel is blank and dark. The pack keeps the last keys
it was given, so they show from the next switch-on.

### Menu

Turn either dial to move, **Enter** to pick and again to finish, **Menu** to go back a step. It closes by itself
after 20 seconds untouched. Changes take effect at once and are kept through power-off.

| Entry | Sets |
|---|---|
| Volume | Earpiece volume, dB |
| Sidetone | How loud you hear yourself: Off, 1 to 8 |
| Headset | Auto (by what is plugged into the 3.5 mm socket), XLR or 3.5 mm |
| Mic boost | Extra microphone level for the headset in use, dB |
| Brightness | Screen and key lights, 1 to 8 |
| Dim after | Dim the screen and the "ready" lights after 10 to 120 s untouched, or Never. Any key, button, dial or call wakes it |
| Key 1 mode .. Key 4 mode | Latch (tap on, tap off), Hold (talk while held), Auto (tap latches, hold is momentary) or Off |
| Info | Name, pack and cell number, signal, battery and hours left, headset in use, firmware version (and a secret: below) |
| Pair to base | Join a base's network over the air (below) |
| Setup mode | Restart into setup mode (below). Hold **Enter** for 2 s to go ahead, **Menu** to cancel |
| Factory reset | Erase every setting, the name, the keys the base gave and the network pairing, then restart. Hold **Enter** for 2 s. The pack then starts with the first-run screen (below) |

### First run

A new pack, or one just factory reset, that is not paired starts with **New pack: set up**: turn a dial to choose,
**Enter** to pick.

- **Pair to base:** straight into pairing (below).
- **Web setup:** restarts into setup mode, to set the pack up from a phone.
- **Skip for now:** the show's screens, on the development network. Pairing stays in the menu.

It stays until a choice is made and is not shown again afterwards (until the next factory reset). The talk keys work
while it shows.

### Cable Run

On the Info page, hold **Fn** and **Enter** together for 2 s. Steer a cable round the stage with either dial
(clockwise turns right, anticlockwise left) and collect the rolls of gaffer tape. Each roll makes the cable longer and
a little faster; running into the edge or the cable itself tangles it. **Enter** starts, **Menu** leaves. The best
score is kept until the pack is switched off.

It never gets in the way of comms: the talk keys and Reply keep working, **Fn** and a dial still set the volume, audio
and radio run as normal, and an incoming call closes the game so the call shows.

![The first-run screen and Cable Run](cable_run.png)

### Pairing a pack

A pack belongs to one base's network. To add a new pack, or move one to another base:

1. Put the base into pairing mode (on a test base, the console: `radio pair`).
2. On the pack: **Menu** > **Pair to base**, **Enter**. (Or from setup mode's page: **Pair over the air**, or from
   the first-run screen.) The link light flashes blue and the screen says
   "Searching", then the base's name.
3. Both the pack and the base show the same **4-digit code**. If they match, hold **Enter** on the pack for 2 s
   (a bar fills). The pack says "Paired" and joins the base. If they differ, press **Menu**: someone else may be
   pairing at the same moment; try again.
4. **Menu** at any point cancels and the pack goes back to the network it had. It gives up by itself after 2
   minutes without finding a base, or 1 minute with the code unanswered.

The pack is off its network while pairing, so its talk keys do nothing until it has finished. Pairing can also be
typed in setup mode or on the console (below), for a base that has no pairing mode.

### Setup mode

For things easier done from a phone: the pack's name, every setting, pairing it to a network, a firmware update, and
its status. No audio or radio while in it.

1. Menu > **Setup mode**, hold **Enter** 2 s; or hold **Menu** while switching the pack on, until it buzzes; or
   **Web setup** on the first-run screen. The
   pack shows a QR code, a Wi-Fi name (OTC-xxxxxx) and a password. The password is new every time.
2. Scan the QR code with the phone's camera, or join that Wi-Fi network and type the password. The set-up page
   opens by itself; if not, go to **http://10.0.0.1**.
3. **Name:** shown on the pack until the base gives it one. **Settings:** every stored setting, with its range.
4. **Network pairing:** **Pair over the air** restarts the pack into the show with its pairing screens open (put
   the base in pairing mode first, then check the code as above). Or by hand: the network ID and 32-digit key from the base. "Make a new network" makes a fresh
   key and shows it once, for pairing other packs to this one when it is a test base. Used from the next restart.
5. **Firmware update:** choose the release's `opentheatrecomms-beltpack-<version>-ota.bin` (or `beltpack.bin` from
   your own build) and Install. The pack checks it is a beltpack image, restarts into it, and keeps it once it has
   run 10 s; a firmware that cannot start is replaced by the old one at the next start.
6. **Done** restarts into the show. So does holding **Menu** for 2 s on the pack, any reset, or 15 minutes with no
   phone connected.

The console has the same: `pair`, `name`, `setup`, `factory_reset yes`. For tests, `press <button> [ms]` and
`press <left|right> <clicks>` work the buttons and dials as if by hand.

### Screen

- **At power-on:** the pack's name and firmware version for 1.5 s. Talk keys always start closed.
- **Top line:** signal bars and the pack's name (from the base, else its own from setup mode, else its number, P3), or "Searching", "Joining",
  "No radio"; a padlock when locked; battery charge (a + while charging), with a small sideways USB trident beside it while on USB power (the trident
  alone when no cell is fitted).
- **Middle:** a tile per key, laid out as the dials pair them (keys 1 and 2 on the left, 3 and 4 on the right): its
  channel (CH 1 to CH 16), listen level and level bar. A tile fills in white while you talk on it; a small corner triangle marks the key
  each dial sets; the tile being turned gets a thick outline.
- **Banner:** when you start talking, calling or replying, it says so in big letters for 1.5 s ("TALK CH 3",
  "CALL CH 2", "REPLY P7"); while someone is calling you it stays up ("P7 CALLS").
- **Bottom line:** a call ("Call: Pack 7", shown for 10 s after it ends), "Reply: Pack 7" while Fn is held for Reply,
  or the level being set; "Weak signal" when the link is poor; otherwise who is talking ("P7 on CH 2").
- **Notices:** "Locked", "Talk off by base" (the base switched your talk keys off, with one buzz) and the like show on
  the bottom line for 2 s.

### Lights

| Light | Meaning |
|---|---|
| Key, dim white | Ready (off while the screen is dimmed) |
| Key, green | Someone is talking on that channel |
| Key, red | You are talking on it |
| Key, red flashing | You are calling on it |
| Key, amber flashing | Someone is calling you on it (with three buzzes) |
| Key, off | No channel on that key, or a key that only listens (green while someone talks there) |
| Left status, green | Connected to a base |
| Left status, amber flashing | Looking for a base, or joining |
| Left status, red | The radio is not working |
| Right status, amber | Charging |
| Right status, green | Charged (on USB) |
| Right status, red flashing | Battery under 15 % |

### Battery

The status bar shows the charge, and Info shows the hours left at the present drain. Under 15 % the right status
light flashes red. When the cell stays below 3.30 V for 10 seconds the pack says "Battery empty", keeps any level
or setting just changed, buzzes once and switches itself off, before the cell's own protection would cut it dead.
It never does this on USB power. Switched on again with a flat cell, it runs about 10 seconds and switches off
again. The threshold is "Switch off when the battery is below" under Advanced in setup mode (3.00 to 3.60 V).

The + beside the charge shows only while the charger is charging. When the cell is full the charger stops, the
right status light turns green, and it starts again only once the cell falls to about 4.05 V. On USB the pack runs
from USB rather than the cell, so that takes a long time: a pack left plugged in can sit in the low 90s with no +.

### If a pack restarts by itself

A pack restarts itself if part of its firmware stops for more than a few seconds, and comes back in its slot with the
same settings. If the top board's cable comes loose, the keys, screen and lights stop and come back on their own
once it is pushed home. Each restart after a crash, a stuck task or a dip in power is counted: the `faults` console
command, or "Fault restarts" on the setup page, shows how many and the latest, for the show report.

## Mixer server

The server mixes for every base that sends it frames: audio, calls, Reply and the talk lights, with each pack's name
and keys set on its web page. No base firmware talks to it yet; `otc-sim` (below) stands in for a base. On the Mac or a Linux PC, with Go and libopus installed
(`brew install go opus pkg-config`, or `apt install golang libopus-dev pkg-config`):

```bash
cd Firmware/server
```

```bash
go run ./cmd/otc-server
```

It listens on UDP port 4950 and logs each base as it appears. Every 10 s it logs each pack's uplinks heard and lost
(with the loss in %), how many were filled in, battery and signal: for a walk test, walk and read the pack's line.

Its web page is at **http://localhost:8080** (from another computer, the server's address and port 8080; `-http`
changes it). It shows every pack as a card: its name (else its number), permanent ID, its four talk keys (red while talking) with their
listen levels, a meter of its voice, battery (amber under 15 %), signal, and uplinks lost (amber from 2 %); a pack
not heard for half a second fades. The top line counts bases, packs and talkers, and how long each frame's mix takes
(it must stay well under 20 ms; the 10 s log lines give the longest too). Below, each base: network, address, frames received, and frames that arrived too late to mix.

**Edit** on a pack's card sets the pack up: the name shown on the pack (up to 12 characters), and for each key its
channel (1 to 16) and whether it talks and listens there. **Save** applies it at once. The server keeps it in
`packs.json` in the folder it was started from (`-config` names another file), under the pack's permanent ID, so it
follows the pack through restarts of the pack, the base or the server. If the file is damaged (say, edited by hand), the server
still starts: it logs what was wrong, moves the file aside as `packs.json.bad-<date>-<time>`, and keeps the packs it
could read; the others mix with their keys on channels 1 to 4 until set again. Edit shows once the pack's base has sent its
roster, within a second of the pack joining. The keys go to the pack's base too, for the pack's tiles; until there is
base firmware to pass them on, a pack still shows CH 1 to CH 4 whatever its keys are mixed by.

To try it without boards, in a second terminal:

```bash
go run ./cmd/otc-sim -packs 6 -seconds 20 -loss 5
```

a base with six simulated packs, each talking a tone in turn, with 5 % of uplinks lost. The report shows, per pack,
how many downlinks came back, how much of the others' talking it heard, and that it never heard itself.

