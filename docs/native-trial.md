# RG28XX native game trial

The stock USB shell uploads a kernel into RAM. OneCart saves the current
game and kexec starts the trial. The trial has a watchdog and reboots to
the system card. Start from ordinary OneCart with its USB shell enabled.
Keep USB and power connected until the trial exits.

## Local build

Use the Debian trixie image pinned in tools/build.sh. Mount this worktree
at /w, a read-only Git checkout of
[burnout3-native](https://github.com/u0rhs/burnout3-native/tree/7c988a9d326ac3727285eebdbdfe4b19821c68a1)
at /port and isolated Linux volumes at /build and /kbuild. In that container run

    bash /w/tools/native-deps.sh
    bash /w/tools/native-port.sh
    bash /w/tools/native-trial.sh sdl

Each trial build replaces out/kernel/Image. On the host, from this checkout
with pyserial installed, run

    python -B tools/native-usb.py out/kernel/Image

The sdl test submits 120 clears. Mesa PanVK exposes no Vulkan displays on
this board. The trial uses SDL's offscreen Vulkan driver and downloads a
320×240 BGRA texture, then rotates and doubles it to the physical 480×640
framebuffer. The CPU presents the preceding frame while the GPU draws the
next. The timing includes readback and the panel copy. It does not measure
the game's frame rate.

Mesa 26.1.6 requires experimental PanVK here. tests/sdl-panvk.patch lets
the opted-in test process try a nonconformant driver and avoids requesting
unsupported shader clip distances. Shaders requiring them may still fail.
The normal firmware uses neither this SDL nor Mesa. The trial also reduces
SDL's Vulkan allocator pages to 2 and 4 MiB and enables 512 MiB of virtual
swap on zram. Compressed pages still use physical memory. Nothing swaps to SD.
The renderer keeps 64 ticks of recent history in the trial. The PC default
of 1,200 ticks holds many decoded movie frames and exhausted RAM in the
menus on this device. Long replay history and photo mode are untested.

## Disc and game

Copy mode is specific to this development card. Check the controller,
partition ID, sector count and ext4 checks in tests/native-slot.h before
using a different card. The source is the user's US SLUS-21050 PS2 ISO.
Keep disc data, build outputs and logs private. In the container run

    bash /w/tools/native-trial.sh copy

Then run on the host

    python -B tools/native-usb.py out/kernel/Image --disc "path/to/disc.iso"

The transfer writes a new file, checks CRC32 against a full readback and
renames it to onecart-b3/game.iso without replacing existing files. An
interrupted copy can leave a .partial file. Inspect it before retrying.

Finally build with `bash /w/tools/native-trial.sh game` and run the host
command without --disc. The game trial mounts the data partition read-only.
It uses single-sample rendering and bilinear filtering, disables several
effects and keeps user data in RAM. The trial uses the game's own audio
through SDL and ALSA on hw:0,0. Manual play starts at 4/20. Automated
race runs start muted. The volume keys adjust playback gain in 20 steps
and show a bar for 1.2 seconds. Audio gaps occur when simulation runs late.
The timed run is for diagnosis. It has no persistent
saves, permanent boot selector or hibernation.

The default timed run lasts 85 seconds. Use `--seconds 180` for a longer
manual trial (10 to 600 seconds). Optional `--keys` accepts the port's
comma-separated VBlank, SDL scancode and button state triples, for example
`--keys 500:41:1,510:41:0` for Start. Without this argument, no keys are
scripted. For a timed attempt at Single Event on a fresh profile, use
`--race --seconds 195` instead of custom keys. Inputs are tied to VBlank
numbers and can miss a menu when loading times change. The test uses
SDL's controller if one is available, or maps
the H700's evdev buttons to a virtual gamepad. It saves the last sampled
nonblank frame to out/panel.ppm on the host after the process exits.
In race mode, out/panel-early.ppm and out/panel-middle.ppm sample the
first sufficiently lit frames at or after 125 and 155 seconds from
display setup. Check timestamps before using them. A short run or a
blank panel can leave a previous run's files in place.

The port reports front-end and race frame rates separately. Compare
the panel counters over matching time intervals, check the captures and
watch for repeated hashes. Blank frames can inflate the reported average.
The game's VBlanks per second measure simulation progress, independently
of how often the renderer presents a frame.

Run `python -B tests/native-usb-test.py` for the host protocol checks.

## RG28XX results

With the US C3_V1 Single Event and `--race --seconds 190`, the renderer
reported 946 race frames at 11.9 FPS, up from 7.4 FPS with the same track
visible before the extra culling and car detail changes. The front end
averaged 42.6 FPS including movies. Captures at 40, 120 and 69 mph showed
the course. The test ended cleanly and rebooted to stock OneCart.

The offscreen backend submits route uploads separately. With batched
uploads and whole-course rendering the car and HUD appeared over empty
sky. The working version uses the game's visible units, skips track boxes
outside the camera or beyond 170 m, and requests car LOD 2. Expect distant
objects to pop in. Other tracks, split screen and long sessions are untested.

Median race frame time was 84.3 ms, including 78.8 ms for draw and GPU
waits. The simulation advanced about 31–36 VBlanks/s during driving against
a target of 59.94. The audio engine reported 169 underruns over the trial.
Further work needs both faster rendering and faster simulation.
