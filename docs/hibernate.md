# Linux hibernation on the RG28XX

The experimental **RG28XX DDR4** image uses one kernel and one runtime. Replace
`oclab/game` with a trusted, standalone AArch64 executable from a PortMaster port. Keep the name
`game`, with no extension. No game-specific build, serialization API or source changes are involved.
The runtime identifies the game and build by their contents. Switching binaries leaves the previous
game's state on the card. Returning to the same binary and runtime selects that state again.

## Trying the image

Use a spare card. Writing the image replaces its contents. The image is a development build with no maintenance
shell. It boots straight into the supplied game. Tap Power to save and turn off. On the next boot it looks
for a matching `oclab/*.state`. To get past a damaged snapshot, move that file off the card while powered off.
Keep the card private. A snapshot includes kernel and user memory. The checksum detects accidental damage,
but anyone who can replace files on the card can also replace privileged code. Use only your own snapshots.

The live display path reads SDL2 software frames and rotates them onto the 480×640 framebuffer. The D-pad
sends arrows, Start and A send Enter, Select sends Escape, B sends Space, and X/Y send M/Tab.
This follows the Manic Miner keyboard profile. Fullscreen software windows use a 320×240 logical
display. The USB serial query `?` reports recent frame counts, rates and initial button presses.
Only a subset of ports will work with this keyboard mapping. Sound is disabled. The trial has no launcher,
PortMaster shell environment, GPU acceleration, support for arbitrary external game data, persistent home
directory, independent manual save slots or rewind. A port with a script, engine, assets or additional shared
libraries needs a compatible launch environment. The snapshot mechanism itself is independent of SDL.

## Hardware evidence

The RG28XX ran one RAM-loaded kernel with three unmodified PortMaster binaries. The experiment captured a
frame, stopped the process, wrote a compressed Linux snapshot to FAT, restarted the board and reloaded
the same kernel through the installed firmware's USB maintenance shell. After restoring memory it checked
the frame again before presenting it, then verified the same process progressed to another frame.

| Native binary | Compressed payload | Freeze through file commit | Frame 10 before and after | Frame 20 |
|---|---:|---:|---|---|
| Manic Miner | 17,672,007 bytes | 2.827 s | `01ef5f3e` | `4394c5d8` |
| 0RBE | 22,346,932 bytes | 3.285 s | `120fcd3f` | `9f27b2c9` |
| Monk Tower | 21,942,225 bytes | 3.184 s | `c2fa0aec` | `3172d539` |

The checksums cover the rendered SDL frame. A separate timed Manic Miner run opened the H700 gamepad,
wrote to fb0 and continued after a supervisor-initiated stop without the frame probe triggering the save.
The final timed run saved in 2.811 s. The restore kernel reached the atomic restore call at 1.680 s of
kernel uptime. Linux then resumes the old clock, so subtracting timestamps across the restore gives an
invalid duration.

In a separate direct SD test, tapping Power in Manic Miner committed 20,198,823 compressed bytes
in 2.807 s from detection. After power-on the same session presented frame 325 at 4.822 s on
the hardware reset counter, then advanced beyond frame 4,000. A fresh start took 2.549 s to first
panel write. These exclude final power rail shutdown and the physical button hold respectively.
The original 1024×768 software path was sluggish even before saving, and controls were reported
unresponsive.

The revised 320×240 build ran Manic Miner at 60 fps on the same RG28XX. Fresh boot reached the
first panel write in 2.424 s. A physical Power press committed 20,123,261 compressed bytes
in 2.778 s. After cold boot the first panel write was frame 2,630 at 4.771 s from reset with
the same process identifier. The first two 120-frame timing windows spanning the interruption and
catch-up reported 41.7 and 106.9 fps, then 60.0 fps for the next two windows. The SDL bridge
reported Left, Right, A and B presses after resume. These are game presentation calls per second,
not measurements of panel refresh. This test used the same kernel and game with an updated
supervisor and SDL bridge. The previous snapshot needs its original runtime.

With parallel compression, one **software restart** committed 20,180,766 bytes in 2.523 s.
Frame 314 reached the panel buffer 4.549 s after reset and the game returned to 60 fps.
A second restart lost USB communication after the host opened the port during restore.
The development build now disconnects the temporary kernel's USB gadget before restoring
memory and reconnects the resumed console. With this change and the host waiting before opening
USB, four consecutive software restarts on the same handheld restored the same session and
returned USB status without a cable replug. The test measures the combined behavior of both
changes. It does not isolate the USB driver or test connecting during atomic restore.

| Restart | Save to commit | Reset to first resumed panel write | Resumed frame |
|---|---:|---:|---:|
| 1 | 2.519 s | 4.562 s | 1,210 |
| 2 | 2.567 s | 4.588 s | 1,911 |
| 3 | 2.566 s | 4.590 s | 2,065 |
| 4 | 2.604 s | 4.599 s | 2,218 |

For side-by-side development on an existing RG28XX card, preserve the stock boot entries and
save the original selector as `onecart/model.before-lab.txt`. Only a boot with both
`oclab.auto=1` and `oclab.dev=1` enables the serial command `stock` followed by LF. It saves
the session, restores that selector and reboots. A changed runtime starts a separate session.
The same flags enable `cycle` followed by LF to save and restart once. Wait for the game
to return before opening the port. The first USB enumeration may be the restore kernel.
With pyserial installed, `python tools/test-hibernate-device.py COM4 --count 3` runs three
save and restart cycles on an attached live development build. Substitute its actual port.
This replaces the active lab snapshot each time. The script records each response under
`out/hibernate/h700` and checks for a later frame in the same session. The latest fps window
can include time spent suspended or catching up. Let the game settle to measure sustained fps.
For recovery with no reader, `bash uboot/build.sh felstock` builds a RAM-only FEL loader
that boots the existing slot 1 `onecart/extlinux/rg28xx.conf` without changing the card selector.

## How it works

The trial init copies the game, supervisor and SDL helper into RAM and unmounts the FAT card. PID 1
stops the game on Power or lid close. It freezes userspace, requests a kernel snapshot through
`/dev/snapshot`, reads it into RAM, compresses four independent LZ4 segments in parallel and
writes the result to a temporary file. Restore checks each compressed segment and decompresses
it while reading subsequent segments. All workers finish before the kernel consumes the image.
Only a completed write replaces the old state. The card is unmounted before shutdown. Restore reads
and validates the file, unmounts the card and hands memory back to the kernel. Holding no live FAT
mount in the snapshot allows the card to be edited between boots.

This prototype caps raw snapshots at 96 MiB and requires free space for the new compressed snapshot
plus 5 MiB while retaining the old one. A failure is recorded in `oclab/log.txt` and ends the trial.
Inspect the log before relying on a new save. A larger game may need a streaming implementation.

## Reproduction

Start with a configured OneCart build volume, the normal kernel outputs and the DDR4 boot loader.
Use Docker for the kernel and Linux for the other steps. On Windows the Docker steps can run from Git Bash
and the Linux steps from WSL. Avoid concurrent kernel builds because they share the configured tree.

```sh
bash uboot/build.sh cart-ddr4
bash tools/build.sh
bash tools/hibernate-runtime.sh
LAB_H700=1 bash tools/hibernate-kernel.sh
bash tools/hibernate-image.sh /absolute/path/to/manicminer.aarch64
LAB_CORRUPTION_TEST=1 bash tools/test-hibernate-image.sh /absolute/path/to/{orbe,monktower}.aarch64
```

The output is `out/hibernate/h700/rg28xx-lab.img`. The image test runs a private copy under QEMU virt,
using an init shim to map the FAT volume and a six-second timer in place of the physical button.
Additional binaries replace only the game file in the copy. The timed VM test injects SDL key events
so games that wait for input redraw. It requires another frame from the same session after restoration.
The optional corruption check flips the final byte in the private copy and requires rejection and
power-off. U-Boot, USB enumeration and the physical panel are bypassed.

The independent swap-backed VM test exercises two complete power cycles per process and compares
rendered-frame hashes and a per-process random identifier. The display probe injects SDL keys for
games that only repaint on input. It never saves or restores game memory.

```sh
bash tools/hibernate-kernel.sh
bash tools/test-hibernate.sh /absolute/path/to/{manicminer,orbe,monktower}.aarch64
```

Linux tools include the AArch64 cross GCC and libc, Python 3, CMake, curl, make, cpio, QEMU system ARM,
mtools, lz4, sfdisk, mkswap and mkfs.ext4. Example binaries came from
[PortMaster-New at d86dfad](https://github.com/PortsMaster/PortMaster-New/tree/d86dfad2343b74cf3d6fa86d97086082ab43161d/ports)
under `manicminer/manicminer/`, `0rbe/0rbe/` and `monktower/monktower/`. The repository contains
no game binaries. Keep locally built images private pending a redistribution review.
