# OneCart

A one-game firmware for Anbernic's H700 handhelds (RG28XX, RG34XX, RG35XX, RG40XX, RG CubeXX and RG SP families): the SD card in slot 1
is a cartridge. Power on and you are back in the game where you left
it, in about two and a half seconds. Power off and it saves exactly where you were.

- Boots straight into the last save state; nothing else ever runs, and a tap on Menu is the only menu.
- The power button saves the state (from the moment it was pressed) and switches off with a picture-tube effect.
- The battery save (`.sav`) is written as soon as the game changes it, and the state every few minutes, so a flat battery loses little.
  A write the card refuses is tried again and never replaces the old file; the menu says so while saving fails.
- Volume and brightness are remembered.

## The card

One FAT32 partition. Everything that matters sits in its root:

| File | What it is |
|---|---|
| `<game>.gba` (or `.gb`, `.gbc`) | the game: the first ROM found in the root |
| `<game>.sav` | its battery save, compatible with other emulators |
| `<game>.state` | the resume state (mGBA format) |
| `<game>.state.1` | the manual save slot (Menu+Select / Menu+Start) |
| `onecart.ini` | settings: picture rotation, scaling, filter, colours and ghosting, fast-forward speed, rewind length, autosave interval, volume, brightness |
| `boot/`, `extlinux/` | the firmware |

### A second cartridge in slot 2

A card in slot 2 with a ROM in its root (FAT32 or exFAT, nothing else needed) is played instead of the game on the slot 1 card. Its `.sav`
and states are kept on that card, so each game keeps its own progress: take the slot 2 card out and the slot 1 game resumes where it was.
Settings stay on the slot 1 card. Swap cards with the handheld off (the power button saves first). An empty slot 2 costs the boot nothing:
its card-detect switch is read directly.

## Controls

A tap on **Menu** pauses the game under a small menu:

- **Info:** the battery level and how long you have played.
- **Rows:** resume, save or load the manual slot, volume, brightness, fast-forward speed, reset the game, save and power off, and the
  picture:
  - **Picture:** sharp (whole-number scale), fill (as large as fits, keeping the shape) or stretch (the whole screen).
  - **Filter:** none, scanlines or LCD grid (even with the sharp picture).
  - **Colors:** as the game draws them, or the GBA screen's (mGBA's colour correction).
  - **Ghosting:** off, simple, smart or LCD (mGBA's interframe blending). Some games rely on it for transparency effects, such as F-Zero
    and the Boktai series.
- **Navigation:** D-pad up and down picks a row, left and right change a value, A chooses, B or Menu goes back.

Changes are kept in `onecart.ini`.

Held with another button, Menu is a modifier instead:

| Buttons | Action |
|---|---|
| Power | save and switch off |
| Vol+ / Vol- | volume |
| Menu + Vol+ / Vol-, or Menu + Up / Down | brightness |
| R2 (hold) | fast-forward |
| Menu + R1 | fast-forward on or off |
| L2 (hold) | rewind |
| Menu + A / Menu + B | turbo A / turbo B on or off |
| Menu + Select | save to the manual slot |
| Menu + Start | load the manual slot |
| Menu + X (hold 1 s) | reset the game (L2 rewinds out of an accidental reset) |
| Select held while powering on | start from the battery save, skipping the resume state (a way out of a state that soft-locks) |

## When no card holds a game

The handheld shows "Utterly Gameless" with what to do, until the power button switches it off. Copy a `.gba`, `.gb` or `.gbc` file to the
`CART` drive and power on again.

## Installing

1. Write `onecart-<version>.img` (from the release) to a microSD card with balenaEtcher, Raspberry Pi Imager or `dd`. A few handhelds
   (some RG35XX 2024 and Plus units) have DDR3 memory instead of DDR4: if the screen stays dark and nothing starts, use
   `onecart-<version>_ddr3.img` instead.
2. On the card (the `CART` drive), open `model.txt` and set your model (the RG28XX is the default):

   | Handheld | `model=` |
   |---|---|
   | RG28XX | `rg28xx` |
   | RG34XX, RG34XX SP | `rg34xx`, `rg34xx-sp` (or `rg34xx-sp-v2-panel`) |
   | RG35XX 2024, Plus, H, Pro, SP | `rg35xx-2024`, `rg35xx-plus`, `rg35xx-h`, `rg35xx-pro`, `rg35xx-sp` |
   | RG40XX H, V | `rg40xx-h`, `rg40xx-v` |
   | RG CubeXX | `rgcubexx` |
   | RG SP | `rg-sp` |

   Some of these came with a second kind of screen that nothing outside tells apart (the `-rev6-panel` and `-v2-panel` names in
   `model.txt`). If the screen stays black or shows garbage, hold power for 10 seconds and try the other name.
3. Copy your own `.gba` ROM into the root of the card. To keep your progress from another emulator, copy its `.sav` too, named like the ROM.
4. Put the card in slot 1 and power on.

Tested on the RG28XX and RG40XX-H; the other models use the same kernel and drivers with their own device trees (from ROCKNIX), and reports are welcome.

To update a card already in use, download the release's `onecart-<version>.update.zip` (`_ddr3.update.zip` for a DDR3 card) and extract
it onto the `CART` drive, replacing the files: only `boot/` and `extlinux/` change, and the game, saves, settings and `model.txt` stay.
Cards from before v0.2.0 need the new image written instead (the boot loader changed); copy the saves back afterwards. With the handheld
running and connected over USB, `tools/deploy.sh` updates it from a build.

## Building

Docker is the only requirement. `tools/build.sh` builds the mGBA core, the frontend and init, the kernel (Linux 7.2 with ROCKNIX's H700
patches, the initramfs built in) and the card image:

```sh
tools/build.sh                         # out/onecart.img, without a ROM
SLOT1=1 tools/build.sh                 # the release cards: out/onecart.img (DDR4) and out/onecart-ddr3.img, boot loaders at 8 KiB
tools/release.sh v0.2.4                # the release files in out/rel: images, update zips and SHA256SUMS, named to sort well on GitHub
ROM=game.gba tools/build.sh            # with a ROM on it
uboot/build.sh cart-ddr4               # the slot-1 boot loaders (TF-A + U-Boot): out/uboot/cart-ddr4.bin, and cart-ddr3
ONLY=userspace tools/build.sh          # only the frontend and init (out/cart, out/init): a minute instead of the kernel's build
tools/unit-test.sh                     # unit tests for card writes, finding the game and onecart.ini (sanitizers on)
tools/test.sh                          # runs the frontend headless under qemu: power cycles, corrupted and unwritable saves, a bad
                                       # onecart.ini, no game, slot 2 (a generated test program; ROM=game.gba for a real game)
tools/deploy.sh                        # installs the build on a running OneCart over USB and restarts it (state saved first)
```

## How it works

- `uboot/`: TF-A and U-Boot with ROCKNIX's H700 memory set-ups (`uboot/h700`). They start the SoC watchdog, read the model from
  `model.txt` and boot its entry, `extlinux/<model>.conf`, at once.
- `kernel/`: a trimmed kernel without network, GPU, USB host, modules or a text console, with the initramfs built in.
- `src/init.c`: PID 1. It finds the card, runs the frontend, and powers off or resets once the card is unmounted.
- `src/maintenance.c`: over USB, the handheld offers a serial console (g_serial) with a small command shell (`tools/oc.py`). With it, a
  running cartridge can be inspected and its files replaced without opening the card slot. `usb_shell = 0` in `onecart.ini` turns it off.
- The frontend, built on the libretro mGBA core, drives the framebuffer, ALSA and evdev directly:
  - `src/cart.c`: the session: start, the game loop (input, frames, pacing, background saves) and the save at power-off.
  - `src/video.c`: the framebuffer, triple-buffered with a flipper thread, scaling, filters, overlays and the power-off effect.
  - `src/audio.c`: the sound card, resampled to the panel's pace. `src/input.c`: buttons, hold-to-repeat and the game's joypad.
  - `src/menu.c`: the menu and the gameless screen. `src/saves.c`: states, the battery save, the background writer and rewind.
  - `src/settings.c`, `src/storage.c`: `onecart.ini` and crash-safe card writes (temporary file, flush, rename), unit-tested in `tests/`.
- `src/hwwdt.c`: the watchdog. Only OneCart feeds it, so any hang restarts the handheld.

## Developing without touching the handheld

`tools/dev.sh` drives a loop where muOS stays on a slot-1 card and OneCart is on a slot-2 card. The loop goes through these steps:

1. muOS reboots into FEL.
2. The PC loads U-Boot over USB, and U-Boot boots the slot-2 card.
3. Any reset lands back in muOS.

Debug images (`DEBUG_SECONDS=n`) play for n seconds, write a screenshot and the log to the card, and reset.

## Licenses

The kernel is GPL-2.0 (sources: kernel.org 7.2 plus the ROCKNIX patches at the commit pinned in `kernel/build.sh`). The mGBA core is MPL-2.0
(libretro/mgba). U-Boot is GPL-2.0 and TF-A BSD-3-Clause. tinyalsa is BSD-3-Clause. Everything needed to rebuild the images is in this repository.
OneCart ships no games.
