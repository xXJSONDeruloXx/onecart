#!/bin/bash
# Lab kernel only. Reuse the configured OneCart kernel tree and leave the
# shipping configuration in place. Do not run concurrently with build.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p out/hibernate
root=$(cygpath -w "$PWD" 2>/dev/null || pwd)
MSYS_NO_PATHCONV=1 docker run --rm -i -e LAB_H700="${LAB_H700:-}" -v "$root:/w" -v onecart-kernel:/kbuild \
  debian:trixie@sha256:3cda3ca472ce45507a5109c6a3907093e24d9ae67d55954c9a07a45665dafba2 bash -es <<'SCRIPT'
export DEBIAN_FRONTEND=noninteractive
cd /kbuild/linux
test -s .config
apt-get update -qq
apt-get install -y -qq gcc-aarch64-linux-gnu make bc bison flex libssl-dev libelf-dev ccache >/dev/null
cp .config /tmp/production-config
trap 'cp /tmp/production-config .config' EXIT
scripts/config -e SWAP -e HIBERNATION -e VIRTIO_MENU -e VIRTIO_MMIO -e VIRTIO_BLK -e EXT4_FS \
  --set-str INITRAMFS_SOURCE "" --set-str LOCALVERSION "-onecart-lab"
dest=/w/out/hibernate
if [ -n "$LAB_H700" ]; then
  dest=$dest/h700
  test -s "$dest/ramfs.cpio"
  scripts/config --set-str INITRAMFS_SOURCE "$dest/ramfs.cpio"
fi
export CCACHE_DIR=/kbuild/ccache CCACHE_MAXSIZE=2G CCACHE_COMPILERCHECK=content
args=(ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- CC="ccache aarch64-linux-gnu-gcc")
make "${args[@]}" olddefconfig </dev/null >/dev/null
for opt in SWAP HIBERNATION VIRTIO_MMIO VIRTIO_BLK EXT4_FS; do grep "^CONFIG_$opt=y" .config; done
make "${args[@]}" -j"$(nproc)" Image >/tmp/build.log 2>&1 || { tail -30 /tmp/build.log; exit 1; }
cp arch/arm64/boot/Image "$dest/"
cp .config "$dest/config"
SCRIPT
