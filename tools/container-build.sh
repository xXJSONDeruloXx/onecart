#!/bin/bash
# Runs inside the Docker container started by tools/build.sh: userspace (mGBA core, frontend, init), the initramfs, the kernel with the
# initramfs built in, and the card image. Sources and build trees are kept in Docker volumes.
# ONLY=userspace stops after the frontend and init (out/cart, out/init): enough for tools/test.sh and CI.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
# the core is pinned: its save-state format and timing are part of what a release ships
MGBA_COMMIT=${MGBA_COMMIT:-7a12d6d4b9acb14c0ae62c9166b6a2f3d08007f6}
TINYALSA_TAG=1.1.1
CC=aarch64-linux-gnu-gcc
step() { echo "== $(date +%H:%M:%S) $*"; }

if ! command -v cmake >/dev/null || ! command -v bison >/dev/null || ! command -v fdtput >/dev/null || ! command -v lz4 >/dev/null \
    || ! command -v ccache >/dev/null; then
  apt-get update -qq
  apt-get install -y -qq gcc-aarch64-linux-gnu g++-aarch64-linux-gnu make cmake git python3 ca-certificates curl mtools dosfstools fdisk \
    bc bison flex libssl-dev libelf-dev rsync xz-utils cpio kmod patch device-tree-compiler lz4 ccache >/dev/null
fi
cd /build
[ -d mgba ] || git clone -q https://github.com/libretro/mgba.git mgba
[ -d tinyalsa ] || git clone -q --branch $TINYALSA_TAG --depth 1 https://github.com/tinyalsa/tinyalsa.git tinyalsa
git -C mgba reset -q --hard
git -C mgba cat-file -e "$MGBA_COMMIT^{commit}" 2>/dev/null || git -C mgba fetch -q origin
git -C mgba checkout -q "$MGBA_COMMIT"
python3 /w/tools/patch-mgba.py mgba
echo "mgba $(git -C mgba rev-parse --short HEAD)" > /w/out/versions.txt

step "mGBA libretro core (static)"
if [ ! -f mgba/build-a64/CMakeCache.txt ]; then
  cmake -S mgba -B mgba/build-a64 -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER=$CC -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ -DCMAKE_C_FLAGS="-O2 -mcpu=cortex-a53" \
    -DBUILD_LIBRETRO=ON -DLIBRETRO_STATIC=ON -DSKIP_LIBRARY=ON -DBUILD_QT=OFF -DBUILD_SDL=OFF -DBUILD_GL=OFF -DBUILD_GLES2=OFF -DBUILD_GLES3=OFF \
    -DUSE_ZLIB=OFF -DUSE_PNG=OFF -DUSE_LIBZIP=OFF -DUSE_MINIZIP=OFF -DUSE_SQLITE3=OFF -DUSE_ELF=OFF -DUSE_LUA=OFF -DUSE_FFMPEG=OFF \
    -DUSE_EPOXY=OFF -DUSE_DISCORD_RPC=OFF -DUSE_JSON_C=OFF -DUSE_EDITLINE=OFF -DUSE_DEBUGGERS=OFF >/build/mgba.log 2>&1 || { tail -30 /build/mgba.log; exit 1; }
fi
make -C mgba/build-a64 mgba_libretro -j"$(nproc)" >>/build/mgba.log 2>&1 || { tail -30 /build/mgba.log; exit 1; }

step "frontend and init (static)"
CART_SRC="cart.c video.c audio.c input.c menu.c saves.c settings.c storage.c device.c log.c hwwdt.c update.c pergame.c guide.c"
INIT_SRC="init.c maintenance.c settings.c storage.c hwwdt.c"
# OneCart's own sources build without warnings; the core and tinyalsa are linked as they come
rm -rf /build/obj && mkdir -p /build/obj
for f in $(echo $CART_SRC $INIT_SRC | tr ' ' '\n' | sort -u); do
  $CC -O2 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -Werror -Itinyalsa/include -Imgba/src/platform/libretro \
    -DONECART_VERSION="\"${ONECART_VERSION:-dev}\"" -c /w/src/$f -o /build/obj/${f%.c}.o
done
$CC -O2 -static -o /build/cart $(printf '/build/obj/%s ' ${CART_SRC//.c/.o}) tinyalsa/src/pcm.c tinyalsa/src/mixer.c -Itinyalsa/include \
  mgba/build-a64/mgba_libretro.a -lm -lpthread
$CC -O2 -static -o /build/init $(printf '/build/obj/%s ' ${INIT_SRC//.c/.o})
aarch64-linux-gnu-strip /build/cart /build/init
cp /build/cart /build/init /w/out/
[ "${ONLY:-}" = userspace ] && exit 0
python3 /w/tools/mkcpio.py /w/out/initramfs.cpio /build/init /build/cart

step "kernel"
bash /w/kernel/build.sh /w/out/initramfs.cpio

step "card images"
lz4 -9 -f -q /w/out/kernel/Image /w/out/kernel/Image.lz4
APPEND="console=tty3 quiet loglevel=0 vt.global_cursor_default=0 consoleblank=0 panic=5 clk_ignore_unused regulator_ignore_unused pd_ignore_unused drm_kms_helper.drm_fbdev_overalloc=300"
# a debug build shows the kernel on the panel and on the USB serial console, and reboots (to muOS) on failure
[ -n "${DEBUG_SECONDS:-}" ] && APPEND="console=tty0 console=ttyGS0,115200 loglevel=7 consoleblank=0 panic=5 onecart.debug clk_ignore_unused regulator_ignore_unused pd_ignore_unused drm_kms_helper.drm_fbdev_overalloc=300"

# onecart/extlinux/<model>.conf for each handheld: the cartridge boot loader picks one by onecart/model.txt. extlinux.conf is the RG28XX's,
# for a model with no entry.
# The LZ4 kernel is half the bytes to read from the card and U-Boot decompresses it in a few tens of milliseconds; if it cannot, the plain one.
boot_entries() {   # <dir> <model>
  cat > "$1" <<EOF
TIMEOUT 0
DEFAULT fast
LABEL fast
  LINUX /onecart/boot/Image.lz4
  FDT /onecart/boot/dtb/$2.dtb
  APPEND $APPEND onecart.boot=lz4
LABEL onecart
  LINUX /onecart/boot/Image
  FDT /onecart/boot/dtb/$2.dtb
  APPEND $APPEND onecart.boot=plain
EOF
}

# card_image <out.img> <dtb dir> <boot loader or "">
card_image() {
  local IMG=$1 DTB=$2 UBOOT=$3
  # the card's root holds only the game and its saves; everything of OneCart's own is in onecart/
  local OC=/build/img/onecart
  rm -rf /build/img && mkdir -p $OC/boot/dtb $OC/extlinux
  cp /w/out/kernel/Image /w/out/kernel/Image.lz4 $OC/boot/
  cp $DTB/*.dtb $OC/boot/dtb/
  for d in $DTB/*.dtb; do boot_entries $OC/extlinux/$(basename $d .dtb).conf $(basename $d .dtb); done
  boot_entries $OC/extlinux/extlinux.conf rg28xx
  cp -r /w/card/. /build/img/
  [ -n "${DEBUG_SECONDS:-}" ] && sed -i "s/^debug_seconds = .*/debug_seconds = $DEBUG_SECONDS/" $OC/settings.ini
  [ -f /w/out/rom.gba ] && cp /w/out/rom.gba "/build/img/${ROM_NAME:-game.gba}"
  # one FAT32 partition from 16 MiB (U-Boot lives in the gap before it on a slot-1 card)
  local PART_MB=$(( $(du -sm /build/img | cut -f1) + 64 ))
  [ $PART_MB -lt 80 ] && PART_MB=80
  rm -f $IMG /build/part.img
  truncate -s $(( (16 + PART_MB) * 1024 * 1024 )) $IMG
  echo "16MiB,${PART_MB}MiB,c,*" | sfdisk -q --label dos $IMG
  truncate -s $(( PART_MB * 1024 * 1024 )) /build/part.img
  mkfs.vfat -F 32 -n CART /build/part.img >/dev/null
  export MTOOLS_SKIP_CHECK=1
  mcopy -s -i /build/part.img /build/img/* ::/
  dd if=/build/part.img of=$IMG bs=1M seek=16 conv=notrunc status=none
  # the cartridge boot loader at 8 KiB, where the boot ROM looks for it. Left out of development images, which go on the slot-2 card: the
  # boot ROM can boot from that slot too when slot 1 fails, and must then find nothing there
  [ -n "$UBOOT" ] && dd if=$UBOOT of=$IMG bs=1024 seek=8 conv=notrunc status=none
  # the update for a card already in use: onecart/boot/ and onecart/extlinux/ only (saves, settings and model.txt stay). The same for DDR4
  # and DDR3 cards, so it is made once
  if [ "$IMG" = /w/out/onecart.img ]; then python3 /w/tools/mkupdate.py /build/img /w/out/onecart-update.zip; fi
  rm -rf /build/img /build/part.img
  echo "$IMG:"; mdir -i $IMG@@16M ::/ | tail -n +4
}

cp /w/out/kernel/dtb/rg28xx.dtb /w/out/kernel/rg28xx.dtb
boot_entries /w/out/extlinux.conf rg28xx
mkdir -p /w/out/extlinux && for d in /w/out/kernel/dtb/*.dtb; do boot_entries /w/out/extlinux/$(basename $d .dtb).conf $(basename $d .dtb); done
# SLOT1=1: the final slot-1 cards with their boot loaders, one for DDR4 handhelds (most) and one for DDR3 ones
if [ -n "${SLOT1:-}" ]; then
  card_image /w/out/onecart.img /w/out/kernel/dtb /w/out/uboot/cart-ddr4.bin
  card_image /w/out/onecart-ddr3.img /w/out/kernel/dtb /w/out/uboot/cart-ddr3.bin
else
  card_image /w/out/onecart.img /w/out/kernel/dtb ""
fi
