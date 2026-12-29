# Native OneCart on RG28XX

For the downloadable two-card release, start with the [quick start](native-quickstart.md).
The procedure below covers development hardware. To reproduce the release
system image, build the firmware, install mtools in the builder and run
`bash /w/tools/native-slot1.sh /path/to/onecart-v0.3.6.img.xz` with the
original DDR4 image from the v0.3.6 release.

The first cartridge runs the native ARM64 Burnout 3 port on OneCart's Linux
kernel. The port reads the player's US PS2 disc image. Neither a PC nor
PortMaster participates in startup. This is a development firmware for a
trusted cartridge. The slot 2 entry point runs as root. Only insert cards
you built or trust.

## Playing and recovery

With both cards installed, power on normally. Allow time for the first
movie to appear. Start skips movies. Playback starts muted on every launch.
Use the volume buttons to adjust it. Finish saving in the game, then hold
Power for about two seconds to shut down. There is no suspend or automatic
save on shutdown. Never remove a card while powered on.

To load the original OneCart once, hold Menu during startup or start with
slot 2 removed. With USB connected, the equivalent command is
`python -B tools/native-control.py stock`. This stops the game and starts
the original kernel from slot 1. The next restart selects native again.
For permanent rollback, power off and copy `onecart/model.before-native.txt`
over `onecart/model.txt` on slot 1. The original kernels, bootloader,
model-specific entries and GBA files stay in place.

## Layout

Slot 1 retains the OneCart bootloader and RG28XX device tree. The selector
`model=ocnative` loads `onecart/extlinux/ocnative.conf`, which points at
`onecart/boot/Native.lz4`. This contains PID 1, zram support, SDL, ALSA,
Mesa PanVK, the panel and input adapters, and the shared runtime.

Slot 2 uses the existing third partition (ext4). The text file
`onecart-active` contains one directory name followed by LF, here
`onecart-b3`. Its contents are

    cart               native entry point built from cartridges/burnout3/cart.c
    native_play        ARM64 game port
    libb3render.so     game renderer
    game.iso           owner's SLUS-21050 disc
    saves/             persistent --saves directory

PID 1 exposes the selected directory at /game and its save directory at
/saves. It starts /game/cart in /tmp without scripted keys or a time limit.
The serial port is optional. `python -B tools/native-control.py status`
queries the boot source, cartridge, latest panel sample, audio and log line.
Panel counts include the movies and menus and do not measure race speed.

## Reproducing the first install

Use the [native trial build and disc copy](native-trial.md) first. This
installer is specific to the development RG28XX and its checked slot 2
partition. Verify enough free space on both cards before installation
(allow 20 MiB on slot 1 and 130 MiB on slot 2 beyond the ISO). Keep all
game files and generated images local. Use separate builds sequentially.

1. In the builder run `bash /w/tools/native-install.sh`. From the host
   run `python -B tools/native-usb.py out/Install-Image`. Expect four
   verified files and exit 0. Wait for the original shell to return.
   The installer compares existing files and refuses mismatches. Inspect
   incomplete files after any interrupted install.
2. In the builder run `bash /w/tools/native-trial.sh firmware`. Test from
   RAM on the host with the commands below. Wait for the game to draw
   frames before requesting status.

       python -B tools/oc.py put out/Native-Image /native-trial.img
       python -B tools/oc.py cmd "kexec /native-trial.img console=tty3 quiet loglevel=0 vt.global_cursor_default=0 consoleblank=0 panic=5 clk_ignore_unused regulator_ignore_unused pd_ignore_unused drm_kms_helper.drm_fbdev_overalloc=300 onecart.native=ram"
       python -B tools/native-control.py status
       python -B tools/native-control.py stock

3. Once back in ordinary OneCart, run `python -B tools/native-activate.py`.
   It stages the compressed firmware, derives the new entry from rg28xx.conf,
   backs up the original selector, switches it last, and requests a save and
   restart. Let the handheld start unaided. Verify `boot=card` and increasing
   frames using the status command above.

The experimental renderer and race performance limitations in the trial
still apply. A successful boot does not verify save round trips or gameplay
speed.
