#!/bin/bash
# Builds OneCart in Docker: the mGBA libretro core as a static library, the frontend and init as static arm64 binaries, the initramfs,
# the kernel with that initramfs built in (kernel/build.sh: ROCKNIX's H700 kernel and patches) and a card image.
#   tools/build.sh                      -> out/onecart.img (FAT32 "CART" with /boot and the files in card/)
#   ROM=/path/to/game.gba tools/build.sh   also copies a ROM onto the image
#   ONLY=userspace tools/build.sh         only the frontend and init (out/cart, out/init), for tools/test.sh
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
mkdir -p out cache
path() { cygpath -w "$1" 2>/dev/null || echo "$1"; }
ROCKNIX=${ROCKNIX:-/c/Users/kurt/steamos-rg40xx/cache}
# the build image, pinned: a rebuild of an old release gets the same compilers
IMAGE=debian:trixie@sha256:3cda3ca472ce45507a5109c6a3907093e24d9ae67d55954c9a07a45665dafba2
[ "${ONLY:-}" = userspace ] && mkdir -p cache/rocknix && ROCKNIX=$ROOT/cache/rocknix
[ "${ONLY:-}" = userspace ] || [ -f "$ROCKNIX/boot/KERNEL" ] || { echo "no ROCKNIX kernel in $ROCKNIX/boot (steamos-rg40xx tools/fetch-rocknix.sh)"; exit 1; }
if [ -n "${ROM:-}" ]; then cp "$ROM" out/rom.gba; else rm -f out/rom.gba; fi
# the version shown in the menu: the release's tag (tools/release.sh), otherwise where the checkout is (v0.3.1-2-gabc1234-dirty)
ONECART_VERSION=${ONECART_VERSION:-$(git describe --tags --always --dirty 2>/dev/null || echo dev)}
MSYS_NO_PATHCONV=1 docker run --rm -e ONECART_VERSION="$ONECART_VERSION" -e DEBUG_SECONDS="${DEBUG_SECONDS:-}" -e SLOT1="${SLOT1:-}" -e ROM_NAME="$(basename "${ROM:-}")" -e ONLY="${ONLY:-}" -v "$(path "$ROOT"):/w" -v "$(path "$ROCKNIX"):/rocknix:ro" -v onecart-build:/build -v onecart-kernel:/kbuild \
  $IMAGE bash /w/tools/container-build.sh
[ "${ONLY:-}" = userspace ] && { ls -l out/cart out/init; exit 0; }
ls -l out/onecart.img out/kernel/Image
