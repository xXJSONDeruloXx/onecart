#!/bin/bash
# Boot the kernel and FAT volume from a private copy of the lab image.
# The timed stop substitutes for pressing Power on an RG28XX.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
image=out/hibernate/h700/rg28xx-lab.img
dd if="$image" of="$work/card" bs=1M skip=16 status=none
aarch64-linux-gnu-gcc -DLAB_VIRTIO -Os -static -s tests/virt-init.c -o "$work/shim"
cd "$work"
echo shim | cpio -o -H newc > shim.cpio
mtype -i card ::onecart/boot/Image.lz4 | lz4 -dc > Image
grep -q 'oclab.auto=1' <(mtype -i card ::onecart/extlinux/rg28xx.conf)
boot() {
  timeout 60 qemu-system-aarch64 -M virt -cpu cortex-a53 -smp 4 -m 512 -nographic -nodefaults -serial stdio \
    -drive if=none,id=card,file=card,format=raw -device virtio-blk-device,drive=card -kernel Image \
    -initrd shim.cpio -append 'console=ttyAMA0 rdinit=/shim oclab.auto=1 oclab.play=6 oclab.testinput=1' -no-reboot > serial.log 2>&1 \
    || { tail -25 serial.log; exit 1; }
  grep 'reboot: Power down' serial.log || { tail -12 serial.log; exit 1; }
  mtype -i card ::oclab/log.txt > log
}
check() {
  boot
  tail -2 log | grep ' saved '
  boot
  tail -2 log | grep ' complete '
  grep ' restored ' log
  grep 'live frame=' log
  # Confirm the original process presented again after atomic restore.
  awk '/lab: panel frame=/ {
    print
    if (!first) { first = $5; next }
    if ($5 == first && $4 != "frame=1") resumed = 1
  } END { exit !resumed }' log || { tail -20 log; exit 1; }
}
check
if [[ ${LAB_CORRUPTION_TEST:-0} == 1 ]]; then
  state=$(mdir -b -i card '::oclab/*.state')
  mcopy -i card "$state" original
  python3 -c 'from pathlib import Path
data = bytearray(Path("original").read_bytes())
data[-1] ^= 1
Path("damaged").write_bytes(data)'
  mcopy -o -i card damaged "$state"
  boot
  tail -1 log | grep ' corrupt 3$'
  mcopy -o -i card original "$state"
fi
for game in "$@"; do
  # Only the game changes. Keep the first game's state on the card.
  mdel -i card ::oclab/game
  mdel -i card ::oclab/log.txt
  mcopy -i card "$game" ::oclab/game
  check
done
mdir -i card '::oclab/*.state'
