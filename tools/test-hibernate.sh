#!/bin/bash
# One ARM64 kernel and one initramfs, a different game on each virtual card.
# No physical block device is used. Run from Linux with a cross-built SDL2.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$PWD/out/hibernate
test -s "$out/Image" || { echo "Run bash tools/hibernate-kernel.sh first" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/card/lib"
cc=aarch64-linux-gnu-gcc
flags=(-O2 -Wall -Wextra -Werror)
"$cc" "${flags[@]}" -static -s tests/hibernate-init.c -o "$work/init"
sdl=${SDL2_BUILD:-${XDG_CACHE_HOME:-$HOME/.cache}/onecart-lab/sdl}
"$cc" "${flags[@]}" -I"$sdl/include/SDL2" -I"$sdl/include-config-release/SDL2" \
  -fPIC -shared tests/hibernate-observe.c -o "$work/card/lib/observe.so" -ldl
cp -L "$sdl/libSDL2-2.0.so.0" "$work/card/lib/"
lib=/usr/aarch64-linux-gnu/lib
cp -L "$lib"/{ld-linux-aarch64.so.1,libc.so.6,libm.so.6,libdl.so.2,libpthread.so.0,libgcc_s.so.1,libstdc++.so.6} "$work/card/lib/"
python3 tools/mkcpio.py "$out/ramfs" "$work/init" -
cd "$work"
test "$#" -gt 0 || { echo "Supply absolute paths to standalone ARM64 games" >&2; exit 1; }
for binary in "$@"; do
  name=$(basename "$binary")
  cp "$binary" card/game
  chmod +x card/game
  truncate -s 32M games
  mkfs.ext4 -qF -d card games
  dd if=/dev/zero of=swap bs=1M count=128 status=none
  chmod 600 swap
  mkswap swap >/dev/null
  truncate -s 0 disk
  truncate -s 161M disk
  printf '1MiB,32MiB,83\n33MiB,128MiB,82\n' | sfdisk -q disk
  dd if=games of=disk bs=1M seek=1 conv=notrunc status=none
  dd if=swap of=disk bs=1M seek=33 conv=notrunc status=none
  log="$out/$name.log"
  : > "$log"
  for boot in 1 2 3; do
    echo "=== $name boot $boot ===" | tee -a "$log"
    timeout 90 qemu-system-aarch64 -M virt -cpu cortex-a53 -m 256 -nographic -nodefaults -serial stdio \
      -kernel "$out/Image" -initrd "$out/ramfs" -append 'console=ttyAMA0 panic=1' -no-reboot \
      -drive if=none,id=card,file=disk,format=raw -device virtio-blk-device,drive=card >> "$log" 2>&1 \
      || { tail -25 "$log"; exit 1; }
    grep -q "lab: frame=${boot}0 session=" "$log" || { tail -25 "$log"; exit 1; }
  done
  grep 'lab:' "$log"
  test "$(grep -c 'lab: launched' "$log")" = 1
  test "$(grep -c 'lab: restored' "$log")" = 2
  test "$(grep -c 'pixels matched after restore' "$log")" = 2
  test "$(grep -o 'session=[a-f0-9]*' "$log" | sort -u | wc -l)" = 1
  grep -q 'lab: PASS' "$log"
done
