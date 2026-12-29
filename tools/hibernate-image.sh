#!/bin/bash
# RG28XX LPDDR4 only. Creates a new lab image, never opens a physical drive.
set -euo pipefail
cd "$(dirname "$0")/.."
game=${1:?path to a trusted standalone PortMaster AArch64 executable}
aarch64-linux-gnu-readelf -h "$game" | grep -q 'Machine:.*AArch64'
d=out/hibernate/h700
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
oc=$work/tree/onecart
mkdir -p "$oc/boot/dtb" "$oc/extlinux" "$work/tree/oclab"
cp "$d/Image" "$oc/boot/"
lz4 -9 -q "$d/Image" "$oc/boot/Image.lz4"
cp out/kernel/dtb/rg28xx.dtb "$oc/boot/dtb/"
cp "$d/run" "$d/observe.so" "$work/tree/oclab/"
cp "$game" "$work/tree/oclab/game"
echo 'model=rg28xx' > "$oc/model.txt"
awk '/^[[:space:]]*APPEND / {$0=$0 " oclab.auto=1"} {print}' out/extlinux.conf > "$oc/extlinux/rg28xx.conf"
grep -q 'oclab.auto=1' "$oc/extlinux/rg28xx.conf"
cp "$oc/extlinux/rg28xx.conf" "$oc/extlinux/extlinux.conf"
truncate -s 272M "$work/image"
printf '16MiB,256MiB,c,*\n' | sfdisk -q --label dos "$work/image"
dd if=out/uboot/cart-ddr4.bin of="$work/image" bs=1024 seek=8 conv=notrunc status=none
fat="$work/image@@16M"
mformat -F -v CART -i "$fat" ::
mcopy -s -i "$fat" "$work/tree/"* ::/
mtype -i "$fat" ::oclab/game | cmp - "$game"
mtype -i "$fat" ::onecart/boot/Image | cmp - "$d/Image"
cp "$work/image" "$d/rg28xx-lab.img"
sha256sum "$d/rg28xx-lab.img"
