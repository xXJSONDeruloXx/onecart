#!/bin/bash
# Package the private ARM64 build for an existing ext4 partition. No disc input.
set -euo pipefail
cd /w
root=$(mktemp -d /build/cart.XXXXXX)
game="$root/onecart-b3"
mkdir -p "$game/saves" out
aarch64-linux-gnu-gcc -Wall -Wextra -Werror -O2 -mcpu=cortex-a53 -static -s cartridges/burnout3/cart.c -o "$game/cart"
aarch64-linux-gnu-strip -o "$game/native_play" /build/game/build/native_play
aarch64-linux-gnu-strip -o "$game/libb3render.so" /build/game/gfx/libb3render.so
chmod 755 "$game"/{cart,native_play,libb3render.so}
echo onecart-b3 > "$root/onecart-active"
tar -C "$root" --owner=0 --group=0 -cf out/burnout3-local.tar onecart-b3 onecart-active
echo "Private cartridge ready in out/burnout3-local.tar"
