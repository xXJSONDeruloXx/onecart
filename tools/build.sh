#!/bin/bash
# Builds OneCart in Docker: the mGBA libretro core as a static library, the frontend and init as static arm64 binaries, the initramfs,
# the kernel with that initramfs built in (kernel/build.sh: ROCKNIX's H700 kernel and patches) and a card image.
#   tools/build.sh                      -> out/onecart.img (FAT32 "CART" with /boot and the files in card/)
#   ROM=/path/to/game.gba tools/build.sh   also copies a ROM onto the image
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
mkdir -p out cache
path() { cygpath -w "$1" 2>/dev/null || echo "$1"; }
ROCKNIX=${ROCKNIX:-/c/Users/kurt/steamos-rg40xx/cache}
[ -f "$ROCKNIX/boot/KERNEL" ] || { echo "no ROCKNIX kernel in $ROCKNIX/boot (steamos-rg40xx tools/fetch-rocknix.sh)"; exit 1; }
if [ -n "${ROM:-}" ]; then cp "$ROM" out/rom.gba; else rm -f out/rom.gba; fi
MSYS_NO_PATHCONV=1 docker run --rm -e DEBUG_SECONDS="${DEBUG_SECONDS:-}" -e SLOT1="${SLOT1:-}" -e ROM_NAME="$(basename "${ROM:-}")" -v "$(path "$ROOT"):/w" -v "$(path "$ROCKNIX"):/rocknix:ro" -v onecart-build:/build -v onecart-kernel:/kbuild \
  debian:trixie bash /w/tools/container-build.sh
ls -l out/onecart.img out/kernel/Image
