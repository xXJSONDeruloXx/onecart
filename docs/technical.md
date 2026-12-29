# OneCart technical documentation

For the native PortMaster experiment, see [one firmware for multiple games](hibernate.md).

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
boot loaders, the kernel, both card images and the update zip), kept as a download on the run for trying a change on a handheld. What
rarely changes is cached between runs: the boot loaders by a hash of `uboot/`, and the kernel's compiles through ccache (a change outside
`kernel/` only relinks it), so a run takes a few minutes. Both workflows share `userspace.yml` and `firmware.yml`.

Releases are built by GitHub Actions: an annotated version tag, whose message is the release notes, does it all.

```sh
git tag -a --cleanup=verbatim v0.3.6 -F notes.md && git push origin v0.3.6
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
