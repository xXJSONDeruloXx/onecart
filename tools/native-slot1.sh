#!/bin/bash
# Run after native-trial.sh firmware. Supply the verified v0.3.6 DDR4 .img.xz.
set -euo pipefail
cd /w
echo 'b58f57a9ff0aba9c139db304695fa255f391ecfd956eb152e64cd1d41ead520d'"  $1" | sha256sum -c -
tmp=$(mktemp -d /build/slot1.XXXXXX)
xz -dc "$1" > "$tmp/slot1.img"
fs="$tmp/slot1.img@@16M"
mtype -i "$fs" ::/onecart/extlinux/rg28xx.conf |
    sed 's@boot/Image.lz4@boot/Native.lz4@;s/boot=lz4/boot=lz4 onecart.native=card/' > "$tmp/ocnative.conf"
echo model=rg28xx > "$tmp/model.before-native.txt"
echo model=ocnative > "$tmp/model.txt"
mcopy -i "$fs" out/Native.lz4 ::/onecart/boot/Native.lz4
mcopy -i "$fs" "$tmp/ocnative.conf" ::/onecart/extlinux/ocnative.conf
mcopy -i "$fs" "$tmp/model.before-native.txt" ::/onecart/model.before-native.txt
mcopy -o -i "$fs" "$tmp/model.txt" ::/onecart/model.txt
mtype -i "$fs" ::/onecart/boot/Native.lz4 | cmp - out/Native.lz4
mtype -i "$fs" ::/onecart/extlinux/ocnative.conf | cmp - "$tmp/ocnative.conf"
mtype -i "$fs" ::/onecart/model.txt | cmp - "$tmp/model.txt"
xz -T4 -3 -c "$tmp/slot1.img" > out/onecart-native-rg28xx-slot1.img.xz
xz -dc out/onecart-native-rg28xx-slot1.img.xz | cmp - "$tmp/slot1.img"
