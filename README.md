<h1 align="center"><img src="docs/img/logo.svg" alt="OneCart" width="560"></h1>

<p align="center">
  <a href="https://github.com/xXJSONDeruloXx/onecart/releases/latest"><img src="https://img.shields.io/github/v/release/xXJSONDeruloXx/onecart?label=release" alt="Latest release"></a>
  <a href="https://github.com/xXJSONDeruloXx/onecart/actions/workflows/ci.yml"><img src="https://github.com/xXJSONDeruloXx/onecart/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
</p>

**A one-game firmware for Anbernic's H700 handhelds.** The SD card in slot 1 is a cartridge: power on and you are back in the game where
you left it, in under three seconds. Power off and it saves exactly where you were.

<p align="center"><img src="docs/img/hero.png" alt="The Minish Cap on OneCart, and the OneCart menu over Metroid Fusion" width="860"></p>

- **Straight into the game.** No launcher, no list of systems, no settings screens. The last save state loads at power-on, and a tap on
  Menu is the only menu.
- **Power off is a save.** The power button (or closing the lid on a foldable) saves the state from the moment it was pressed and switches
  off with a picture-tube effect.
- **Saves you can trust.** The battery save (`.sav`) is written as soon as the game changes it, and the state every few minutes, so a flat
  battery loses little. Every write is checked: one the card refuses is tried again, never replaces the old file, and the Menu says so.
- **Works with RG28XX, RG34XX, RG35XX, RG40XX, RG CubeXX and RG SP handhelds.** GBA, GB and GBC games, with mGBA.

<p align="center"><img src="docs/img/games.png" alt="Advance Wars, Metroid Fusion and Kirby and the Amazing Mirror on OneCart" width="860"></p>

## Quick start

1. Download `onecart-<version>.img.xz` from the [latest release](https://github.com/xXJSONDeruloXx/onecart/releases/latest) and write it to
   a microSD card with balenaEtcher or Raspberry Pi Imager.
2. Unplug the card and plug it back in. On the `CART` drive, set your handheld in `onecart/model.txt` ([the names](#supported-handhelds)).
3. Copy your own `.gba`, `.gb` or `.gbc` file into the root of the card. To keep your progress from another emulator, copy its `.sav` too,
   named like the ROM.
4. Put the card in slot 1 and power on.

If the screen stays dark and nothing starts, your handheld may be one of the few with DDR3 memory (some RG35XX 2024 and Plus units): use
`onecart-<version>_ddr3.img.xz` instead.

## Playing

A tap on **Menu** pauses the game under the menu shown above. **L1 and R1 page** between its three pages, **Guide**, **Menu** and
**Controls**, and the menu opens again on the page and the row you last used, even after powering off.

- **Menu:** the game's name, the battery level, how long you have played the game in all, and OneCart's version; then resume, save or
  load the manual slot, volume, start muted, brightness, fast-forward speed, the picture, reset the game, and save and power off. D-pad up
  and down picks a row, left and right change a value, A chooses, B or Menu goes back.
- **Controls:** every button and what it does, as in the table below.
- **Guide:** a text guide for the game, such as a walkthrough from GameFAQs: copy it as a `.txt` file next to the game (named like the
  game if there are several). Up and down scroll a line, left and right a page, and **A lists its chapters** to jump to one. The guide
  opens where you left it, even after powering off.

<p align="center"><img src="docs/img/pages.png" alt="The guide and controls pages of the menu" width="860"></p>

Changes are kept in `onecart/settings.ini`. Held with another button, Menu is a modifier instead:

| Buttons | Action |
|---|---|
| Power, or closing the lid | save and switch off |
| Vol+ / Vol- | volume |
| Menu + Vol+ / Vol-, or Menu + Up / Down | brightness |
| R2 (hold) | fast-forward |
| Menu + R1 | fast-forward on or off |
| L2 (hold) | rewind |
| X (hold) / Y (hold) | turbo A / turbo B |
| Menu + Select | save to the manual slot |
| Menu + Start | load the manual slot |
| Menu + X (hold 1 s) | reset the game (L2 rewinds out of an accidental reset) |
| Select held while powering on | start from the battery save, skipping the resume state (a way out of a state that soft-locks) |

### The picture

**Picture** sets the size: sharp (a whole-number scale), fill (as large as fits, keeping the shape), crop (the whole screen, keeping the
shape, edges cut off) or stretch (the whole screen).

<p align="center"><img src="docs/img/picture.png" alt="The four picture sizes: sharp, fill, crop and stretch" width="680"></p>

**Filter** adds scanlines or an LCD grid, with any size. **Colors** shows the game as it draws itself, or with the GBA screen's colours
(mGBA's colour correction). **Ghosting** (off, simple, smart or LCD) blends frames as the original screen did; some games rely on it for
transparency, such as F-Zero and the Boktai series.

<p align="center"><img src="docs/img/filters.png" alt="Close-ups of no filter, scanlines, the LCD grid and GBA colours" width="860"></p>

### No game on the card

The handheld says so and what to do, until the power button switches it off. Copy a `.gba`, `.gb` or `.gbc` file to the `CART` drive and
power on again.

<p align="center"><img src="docs/img/gameless.png" alt="The Utterly Gameless screen" width="420"></p>

## The card

One FAT32 partition. Its root holds only the game and its saves; everything of OneCart's own is in the `onecart/` folder. A whole
cartridge, as Windows shows it:

<p align="center"><img src="docs/img/card.png" alt="A OneCart card in Windows Explorer: the onecart folder, Metroid Fusion.gba, Metroid Fusion.sav and Metroid Fusion.state" width="560"></p>

| File | What it is |
|---|---|
| `<game>.gba` (or `.gb`, `.gbc`) | the game: the first ROM found in the root |
| `<game>.sav` | its battery save, compatible with other emulators |
| `<game>.state` | the resume state (mGBA format) |
| `<game>.state.1` | the manual save slot (Menu+Select / Menu+Start) |
| `<game>.txt` | a guide for the game, if you add one (any `.txt` next to the game) |
| `onecart/settings.ini` | settings: the picture, fast-forward speed, rewind length, autosave interval, volume, brightness, the USB shell |
| `onecart/playtime.txt`, `onecart/guide-places.txt` | each game's play time and where its guide was left |
| `onecart/model.txt` | which handheld the card boots on |
| `onecart/log.txt`, `onecart/boot-log.txt` | what the last session and boot did, to send along with a problem report |
| `onecart/boot/`, `onecart/extlinux/` | the firmware |

`settings.ini` can be edited by hand: a value out of range is brought back into range, and your own comments and lines are kept.

### A second cartridge in slot 2

A card in slot 2 with a ROM in its root (FAT32 or exFAT, nothing else needed) is played instead of the game on the slot 1 card. Its `.sav`
and states are kept on that card, so each game keeps its own progress: take the slot 2 card out and the slot 1 game resumes where it was.
Settings stay on the slot 1 card. Swap cards with the handheld off (the power button saves first). An empty slot 2 costs the boot nothing:
its card-detect switch is read directly.

## Supported handhelds

| Handheld | `model=` |
|---|---|
| RG28XX | `rg28xx` (the default) |
| RG34XX, RG34XX SP | `rg34xx`, `rg34xx-sp` (or `rg34xx-sp-v2-panel`) |
| RG35XX 2024, Plus, H, Pro, SP | `rg35xx-2024`, `rg35xx-plus`, `rg35xx-h`, `rg35xx-pro`, `rg35xx-sp` |
| RG40XX H, V | `rg40xx-h`, `rg40xx-v` |
| RG CubeXX | `rgcubexx` |
| RG SP | `rg-sp` |

Some of these came with a second kind of screen that nothing outside tells apart (the `-rev6-panel` and `-v2-panel` names in
`onecart/model.txt`). If the screen stays black or shows garbage, hold power for 10 seconds and try the other name.

Tested on the RG28XX, RG40XX-H and RG35XX SP. The other models use the same kernel and drivers with their own device trees (from ROCKNIX),
and reports are welcome.

## Updating

Copy the release's `onecart-<version>.update.zip` into the root of the card, as it is (don't unzip it), and power on. The handheld checks
it, installs it with a progress bar, deletes it and restarts into your game. The same file fits DDR4 and DDR3 cards. Only `onecart/boot/`
and `onecart/extlinux/` change; the game, saves, settings and `model.txt` stay. A damaged download installs nothing: the handheld says so
and renames it to `.failed`.

<p align="center"><img src="docs/img/card-update.png" alt="The same card with onecart-v0.3.2.update.zip copied into its root, next to the game and its saves" width="560"></p>

<p align="center"><img src="docs/img/update.png" alt="The update screen: UPDATING ONECART V0.3.2, DO NOT POWER OFF, and a progress bar" width="420"></p>

Extracting the zip onto the `CART` drive yourself, replacing the files, does the same (a card on v0.3.0, which has no updater yet, is
updated this way once).

Cards from before v0.3.0 need the new image written instead: the boot loader and the card's layout changed. Copy the game and its saves
off the card, write the image, copy them back into the root and set the model in `onecart/model.txt`. To keep your settings, copy the old
`onecart.ini` to `onecart/settings.ini`.

## Building

Docker is the only requirement. `tools/build.sh` builds the mGBA core, the frontend and init, the kernel (Linux 7.2 with ROCKNIX's H700
patches and panel descriptions, the initramfs built in) and the card image. Everything it fetches is pinned to an exact version or
commit, so it builds the same on any machine.

```sh
tools/build.sh                         # out/onecart.img, without a ROM
SLOT1=1 tools/build.sh                 # the release cards: out/onecart.img (DDR4) and out/onecart-ddr3.img, boot loaders at 8 KiB
tools/release.sh v0.3.4                # the release files in out/rel: the images, the update zip and SHA256SUMS
ROM=game.gba tools/build.sh            # with a ROM on it
uboot/build.sh cart-ddr4               # the slot-1 boot loaders (TF-A + U-Boot): out/uboot/cart-ddr4.bin, and cart-ddr3
ONLY=userspace tools/build.sh          # only the frontend and init (out/cart, out/init): a minute instead of the kernel's build
tools/unit-test.sh                     # unit tests for card writes, finding the game, settings.ini, guides (sanitizers on)
tools/test.sh                          # runs the frontend headless under qemu: power cycles, corrupted and unwritable saves, a bad
                                       # settings.ini, the card's layout, no game, slot 2 (a generated test program; ROM=game.gba for a real game)
tools/deploy.sh                        # installs the build on a running OneCart over USB and restarts it (state saved first)
```

CI runs the unit tests, the userspace build and the headless tests on every push and pull request, and builds the whole firmware (both
boot loaders, the kernel, both card images and the update zip), kept as a download on the run for trying a change on a handheld.

Releases are built by GitHub Actions: an annotated version tag, whose message is the release notes, does it all.

```sh
git tag -a v0.3.4 -F notes.md && git push origin v0.3.4
```

## How it works

```mermaid
flowchart LR
    A[U-Boot] -->|onecart/model.txt| B[Linux]
    B --> C["init (PID 1)"]
    C -->|mounts the card| D["cart: the frontend + mGBA"]
    D -->|fbdev| E[screen]
    D -->|ALSA| F[speaker]
    G[buttons, lid] -->|evdev| D
    D -->|".sav, .state, onecart/"| H[(SD card)]
    C -.->|USB| I[maintenance shell]
```

- `uboot/`: TF-A and U-Boot with ROCKNIX's H700 memory set-ups (`uboot/h700`). They start the SoC watchdog, read the model from
  `onecart/model.txt` and boot its entry, `onecart/extlinux/<model>.conf`, at once.
- `kernel/`: a trimmed kernel without network, GPU, USB host, modules or a text console, with the initramfs built in.
- `src/init.c`: PID 1. It finds the card, runs the frontend, and powers off or resets once the card is unmounted.
- `src/maintenance.c`: over USB, the handheld offers a serial console (g_serial) with a small command shell (`tools/oc.py`). With it, a
  running cartridge can be inspected, its files replaced and its buttons pressed (`press menu+x 1500`) without opening the card slot or
  touching it. `usb_shell = 0` in `onecart/settings.ini` turns it off.
- The frontend, built on the libretro mGBA core, drives the framebuffer, ALSA and evdev directly:
  - `src/cart.c`: the session: start, the game loop (input, frames, pacing, background saves) and the save at power-off.
  - `src/video.c`: the framebuffer, triple-buffered with a flipper thread, scaling, filters, overlays and the power-off effect.
  - `src/audio.c`: the sound card, resampled to the panel's pace. `src/input.c`: buttons, hold-to-repeat and the game's joypad.
  - `src/menu.c`: the menu's pages and the gameless screen. `src/guide.c`: a text guide, wrapped to the screen, and its chapters.
  - `src/saves.c`: states, the battery save, the background writer and rewind. `src/pergame.c`: play time and guide places per game.
  - `src/update.c`: an update zip in the card's root, checked and installed into `onecart/` at power-on.
  - `src/settings.c`, `src/storage.c`: `settings.ini` and crash-safe card writes (temporary file, flush, rename), unit-tested in `tests/`.
- `src/hwwdt.c`: the watchdog. Only OneCart feeds it, so any hang restarts the handheld.

## Developing without touching the handheld

`tools/dev.sh` drives a loop where muOS stays on a slot-1 card and OneCart is on a slot-2 card. The loop goes through these steps:

1. muOS reboots into FEL.
2. The PC loads U-Boot over USB, and U-Boot boots the slot-2 card.
3. Any reset lands back in muOS.

Debug images (`DEBUG_SECONDS=n`) play for n seconds, write a screenshot and the log to the card, and reset. On a running OneCart,
`tools/screenshot.py` saves what is on the screen, and `tools/trial.sh` boots a new kernel once without installing it.

## Licenses

OneCart's own code is licensed under the GNU General Public License, version 2 or (at your option) any later version: see `LICENSE`. The
scanline and LCD grid filters follow mGBA's scanlines and LCD shaders by Dominus Iniquitatis (MIT), as noted in `src/video.c`.

The kernel is GPL-2.0 (sources: kernel.org 7.2 plus the ROCKNIX patches at the commit pinned in `kernel/build.sh`). The mGBA core is MPL-2.0
(libretro/mgba). U-Boot is GPL-2.0 and TF-A BSD-3-Clause. tinyalsa is BSD-3-Clause. Everything needed to rebuild the images is in this repository.
OneCart ships no games. The screenshots were taken on an RG35XX SP and show games only to show the firmware.
