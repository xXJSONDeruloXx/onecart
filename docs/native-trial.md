# RG28XX native game trial

For the standalone cartridge see [Native OneCart](native-cartridge.md).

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
through SDL and ALSA on hw:0,0. All runs start muted.
The volume keys adjust playback gain in 20 steps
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

## Comparing runs

From this checkout with an already prepared card, use the same game image
and script for each run. In PowerShell, use a new log name for each build.

    python -Bu tools/native-usb.py out/kernel/Image --race --seconds 205 2>&1 | Tee-Object -FilePath out/run.log
    python -B tools/native-results.py out/run.log
    python -B tests/native-usb-test.py
    python -B tests/native-results-test.py

The report uses Python 3.10+ and accepts multiple log paths. It uses the first and last panel
samples between the VBlank 7200 and 9000 markers for driving FPS, and the
three corresponding 600-tick intervals for simulation rate. Held frames
come from the port's race motion summary. The panel hashes sample only
every 30th presentation, so they can flag freezes but cannot establish
that every displayed frame was unique. The log also contains periodic
CPU and GPU clock readings, temperature and the port's timing samples.

## RG28XX results

These are individual runs of US C3_V1 Single Event on the same handheld.
Both FPS columns use panel timestamps. The port's internal counter omits
the frame limiter's wait and includes shutdown frames. The race measurement
starts at the first sample after the race marker and stops before shutdown.
Race FPS includes the starting sequence and can include a crash. Driving
FPS covers the matched interval described above. Every run used muted
playback with mixing enabled.

| Build | Race FPS | Driving FPS | Simulation VBlanks/s | Held motion frames |
| --- | ---: | ---: | ---: | ---: |
| Initial 320×240 (431fac3) | 11.8 | 11.3 | 32.9 | 0/789 |
| Car batching and simpler shaders | 18.7 | 18.1 | 30.6 | 3/1430 |
| Distance-based detail and full scene updates | 28.1 | 27.1 | 32.2 | 26/2140 |
| Static geometry expanded at load, uncapped | 39.0 | 38.0 | 31.5 | 549/2966 |
| Same renderer, 30 FPS race limit | 30.0 | 30.0 | 31.8 | 35/2729 |

The offscreen backend submits route uploads separately. With batched
uploads and whole-course rendering the car and HUD appeared over empty
sky. The working version uses the game's visible units and skips track
boxes outside the camera or beyond 106 m (54 m for small objects). At
load time it expands eligible static meshes in triangle order so the
main pass can draw them without indexed fetches. This trades memory for
GPU time. Keep the ordinary index path for meshes over 1,500,000 indices.

The race renderer groups parts by texture per vehicle, transforms and
lights the vertices on the CPU and streams a shared pair of buffers. It
uses car detail level 1 for nearby racers and level 0 farther away. The
simplified daytime shaders and 8-bit scene format trade shading precision,
reflections and some glass, paint and crash deformation details for speed.
Expect distant objects to pop in. Other tracks, night races, split screen
and long sessions are untested.

The simulation targets 59.94 VBlanks/s. A higher presentation rate alone
does not fix slow driving or audio underruns. Halving the scene update
rate produced 334 held frames out of 1,764, so this build retains every
simulation update and limits race presentation separately from the menus.
