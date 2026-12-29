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
  game|firmware)
    "${cc[@]}" tests/native-game.c -o "$root/cart"
    aarch64-linux-gnu-strip -o "$root/native_play" /build/game/build/native_play
    aarch64-linux-gnu-strip -o "$root/lib/libb3render.so" /build/game/gfx/libb3render.so
    ;;
  *) exit 2 ;;
esac
if [[ "${1:-probe}" = sdl || "${1:-probe}" = game || "${1:-probe}" = firmware ]]; then
  "${cc[@]}" -Wno-unused-parameter -shared -fPIC -I/build/sdk/include tests/native-panel.c tests/native-pad.c tests/native-audio.c -L/build/sdk/lib -lSDL3 -lasound -ldl -o "$root/lib/panel.so"
  mkdir -p "$root/usr/share"
  cp -r /usr/share/alsa "$root/usr/share/"
fi
aarch64-linux-gnu-strip "$root/init" "$root/cart"
python3 tools/native-pack.py "$root"
if [[ "${1:-probe}" = firmware ]]; then
  # Keep only the shared runtime in slot 1.
  rm "$root/cart" "$root/native_play" "$root/lib/libb3render.so"
  mkdir "$root"/{card,game,saves}
  "${cc[@]}" -static -s src/native-init.c src/hwwdt.c -o "$root/init"
fi
(
  cd "$root"
  find . -print0 | cpio --null -o -H newc
) >/build/trial.cpio
NATIVE_TRIAL=1 bash kernel/build.sh /build/trial.cpio
if [[ "${1:-probe}" = firmware ]]; then
  cp out/kernel/Image out/Native-Image
  lz4 -9 -f -q out/Native-Image out/Native.lz4
  lz4 -dc out/Native.lz4 | cmp - out/Native-Image
  ls -l out/Native.lz4
fi
