#!/bin/bash
# Run inside an isolated OneCart builder with the ARM64 libraries installed.
set -euo pipefail
cd /w
root=$(mktemp -d /build/native.XXXXXX)
mkdir -p out "$root"/{dev,proc,sys,tmp,disc,lib}
cc=(aarch64-linux-gnu-gcc -Wall -Wextra -Werror -O2 -mcpu=cortex-a53 -Isrc)
seconds=120
if [ "${1:-probe}" = copy ]; then seconds=2400; fi
"${cc[@]}" -DTRIAL_SECONDS=$seconds -static tests/native-init.c src/hwwdt.c -o "$root/init"
case "${1:-probe}" in
  probe) "${cc[@]}" tests/native-probe.c -lvulkan -o "$root/cart" ;;
  sdl) "${cc[@]}" -I/build/sdk/include -DTEST_SDL tests/native-probe.c -L/build/sdk/lib -lSDL3 -lvulkan -o "$root/cart" ;;
  copy) "${cc[@]}" tests/native-copy.c -lz -o "$root/cart" ;;
  game)
    "${cc[@]}" tests/native-game.c -o "$root/cart"
    aarch64-linux-gnu-strip -o "$root/native_play" /build/game/build/native_play
    aarch64-linux-gnu-strip -o "$root/lib/libb3render.so" /build/game/gfx/libb3render.so
    ;;
  *) exit 2 ;;
esac
if [[ "${1:-probe}" = sdl || "${1:-probe}" = game ]]; then
  "${cc[@]}" -Wno-unused-parameter -shared -fPIC -I/build/sdk/include tests/native-panel.c tests/native-pad.c tests/native-audio.c -L/build/sdk/lib -lSDL3 -lasound -ldl -o "$root/lib/panel.so"
  mkdir -p "$root/usr/share"
  cp -r /usr/share/alsa "$root/usr/share/"
fi
aarch64-linux-gnu-strip "$root/init" "$root/cart"
python3 tools/native-pack.py "$root"
(
  cd "$root"
  find . -print0 | cpio --null -o -H newc
) >/build/trial.cpio
NATIVE_TRIAL=1 bash kernel/build.sh /build/trial.cpio
