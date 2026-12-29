#!/bin/bash
# Build an upload-only installer, never embed the disc.
set -euo pipefail
cd /w
root=$(mktemp -d /build/installer.XXXXXX)
mkdir -p "$root"/{dev,proc,sys,tmp,disc,payload}
cc=(aarch64-linux-gnu-gcc -Wall -Wextra -Werror -O2 -mcpu=cortex-a53 -Isrc -static -s)
"${cc[@]}" -DTRIAL_SECONDS=240 tests/native-init.c src/hwwdt.c -o "$root/init"
"${cc[@]}" tests/native-install.c -o "$root/cart"
"${cc[@]}" cartridges/burnout3/cart.c -o "$root/payload/cart"
aarch64-linux-gnu-strip -o "$root/payload/native_play" /build/game/build/native_play
aarch64-linux-gnu-strip -o "$root/payload/libb3render.so" /build/game/gfx/libb3render.so
echo onecart-b3 > "$root/payload/onecart-active"
(cd "$root"; find . -print0 | cpio --null -o -H newc) >/build/install.cpio
NATIVE_TRIAL=1 bash kernel/build.sh /build/install.cpio
cp out/kernel/Image out/Install-Image
