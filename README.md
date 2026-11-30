# OneCart

A one-game firmware for the Anbernic RG28XX: the SD card in slot 1 is a cartridge. Power on and you are back in the game where you left
it, in about two and a half seconds. Power off and it saves exactly where you were.

- Boots straight into the last save state; nothing else ever runs, and a tap on Menu is the only menu.
- The power button saves the state (from the moment it was pressed) and switches off with a picture-tube effect.
- The battery save (`.sav`) is written as soon as the game changes it, and the state every few minutes, so a flat battery loses little.
- Volume and brightness are remembered.

## The card

One FAT32 partition. Everything that matters sits in its root:

| File | What it is |
|---|---|
| `<game>.gba` (or `.gb`, `.gbc`) | the game: the first ROM found in the root |
| `<game>.sav` | its battery save, compatible with other emulators |
| `<game>.state` | the resume state (mGBA format) |
| `<game>.state.1` | the manual save slot (Menu+Select / Menu+Start) |
| `onecart.ini` | settings: picture rotation and scaling, fast-forward speed, rewind length, autosave interval, volume, brightness |
| `boot/`, `extlinux/` | the firmware |

### A second cartridge in slot 2

A card in slot 2 with a ROM in its root (FAT32 or exFAT, nothing else needed) is played instead of the game on the slot 1 card. Its `.sav`
and states are kept on that card, so each game keeps its own progress: take the slot 2 card out and the slot 1 game resumes where it was.
Settings stay on the slot 1 card. Swap cards with the handheld off (the power button saves first). An empty slot 2 costs the boot nothing:
its card-detect switch is read directly.

## Controls

A tap on **Menu** pauses the game under a small menu:

- **Info:** the battery level and how long you have played.
- **Rows:** resume, save or load the manual slot, volume, brightness, fast-forward speed, picture (fill or sharp whole-number scaling), reset the game, save and power off.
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

## Installing

1. Write `onecart-rg28xx-<version>.img` (from the release) to a microSD card with balenaEtcher, Raspberry Pi Imager or `dd`.
2. Copy your own `.gba` ROM into the root of the card (the `CART` drive). To keep your progress from another emulator, copy its `.sav` too,
   named like the ROM.
3. Put the card in slot 1 and power on.

To update, copy the new `boot/` folder and `extlinux/extlinux.conf` from a release image over the ones on the card: saves, states and settings
stay. With the handheld running and connected over USB, `tools/deploy.sh` does the same from a build.

## Building

Docker is the only requirement. `tools/build.sh` builds the mGBA core, the frontend and init, the kernel (Linux 7.2 with ROCKNIX's H700
patches, the initramfs built in) and the card image:

```sh
tools/build.sh                         # out/onecart.img, without a ROM
SLOT1=1 tools/build.sh                 # with the boot loader at 8 KiB, for slot 1
ROM=game.gba tools/build.sh            # with a ROM on it
uboot/build.sh cart                    # the slot-1 boot loader (TF-A + U-Boot), out/uboot/cart.bin
ROM=game.gba tools/test.sh             # runs the frontend headless under qemu: starts, saves at power-off, resumes
tools/deploy.sh                        # installs the build on a running OneCart over USB and restarts it (state saved first)
```

## How it works

- `uboot/`: TF-A and U-Boot with the RG28XX's LPDDR4 settings. They start the SoC watchdog and boot `extlinux/extlinux.conf` at once.
- `kernel/`: a trimmed kernel without network, GPU, USB host, modules or a text console, with the initramfs built in.
- `src/init.c`: PID 1. It finds the card, runs the frontend, and powers off or resets once the card is unmounted.
- `src/cart.c`: the frontend, built on the libretro mGBA core. It drives the framebuffer, ALSA and evdev directly. It handles the resume state, saves, hotkeys, rewind and the power-off effect.
- `src/hwwdt.h`: the watchdog. Only OneCart feeds it, so any hang restarts the handheld.
- Maintenance: over USB, the handheld offers a serial console (g_serial) with a small command shell (`tools/oc.py`). With it, a running cartridge can be inspected and its files replaced without opening the card slot.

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
