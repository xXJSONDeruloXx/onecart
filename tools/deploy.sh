#!/bin/bash
# Installs the built firmware on a running OneCart over USB (its maintenance shell) and boots it, keeping saves, states and settings:
# the kernel (both forms), the device tree and extlinux.conf are uploaded and checked, the game saves its state and the handheld
# restarts into the new build. Prints the new boot's log.
#   tools/build.sh && tools/deploy.sh
set -euo pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
oc() { python tools/oc.py "$@"; }
up() { echo "== $1"; oc put "$1" "$2" | tr -d '\r' | grep -E "^(OK|ERR)"; }
up out/kernel/Image.lz4 /card/boot/Image.lz4
up out/kernel/Image /card/boot/Image
# every model's device tree and boot entries; the boot loader picks them by model.txt, which stays as the player set it
for d in out/kernel/dtb/*.dtb; do up "$d" "/card/boot/dtb/$(basename "$d")" >/dev/null 2>&1 || true; done
for c in out/extlinux/*.conf; do up "$c" "/card/extlinux/$(basename "$c")" >/dev/null 2>&1 || true; done
oc cmd "ls /card/model.txt" | tr -d '\r' | grep -q "No such file" && up card/model.txt /card/model.txt
# extlinux.conf (what an older boot loader reads) points into boot/dtb/ only once that is on the card: an older handheld's shell cannot
# make the folder, and an entry whose device tree is missing does not boot. Until then it keeps the device tree where it used to be.
up out/kernel/rg28xx.dtb /card/boot/rg28xx.dtb
if oc cmd "ls /card/boot/dtb" | tr -d '\r' | grep -qx "rg28xx.dtb"; then
  up out/extlinux.conf /card/extlinux/extlinux.conf
else
  echo "== boot/dtb/ is not on the card yet (an older shell): extlinux.conf keeps boot/rg28xx.dtb; deploy again after this boot"
  sed 's#/boot/dtb/rg28xx.dtb#/boot/rg28xx.dtb#' out/extlinux.conf > out/extlinux-legacy.conf
  up out/extlinux-legacy.conf /card/extlinux/extlinux.conf
fi
echo "== restarting"
oc cmd restart | tr -d '\r' | grep -q "^OK" || oc cmd reset | tr -d '\r' | grep -E "^(OK|ERR)" || true
# the port goes away with the reset and comes back with the new boot's shell
for i in $(seq 1 40); do python -c "import sys; from serial.tools import list_ports; sys.exit(any(p.vid == 0x0525 for p in list_ports.comports()))" && break; sleep 0.5; done
for i in $(seq 1 60); do python -c "import sys; from serial.tools import list_ports; sys.exit(not any(p.vid == 0x0525 for p in list_ports.comports()))" && break; sleep 1; done
sleep 2
oc cmd "cat /card/onecart.log" | tr -d '\r'
oc cmd "log" | tr -d '\r' | grep -E "init up|frontend" || true
