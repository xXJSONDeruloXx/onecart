#!/bin/bash
# Installs the built firmware on a running OneCart over USB (its maintenance shell) and boots it, keeping saves, states and settings:
# the kernel (both forms), every model's device tree and boot entries are uploaded into onecart/ and checked, the game saves its state and
# the handheld restarts into the new build. Prints the new boot's log.
#   tools/build.sh && tools/deploy.sh
set -euo pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
oc() { python tools/oc.py "$@"; }
up() { echo "== $1"; oc put "$1" "$2" | tr -d '\r' | grep -E "^(OK|ERR)"; }
up out/kernel/Image.lz4 /card/onecart/boot/Image.lz4
up out/kernel/Image /card/onecart/boot/Image
# every model's device tree and boot entries; the boot loader picks them by onecart/model.txt, which stays as the player set it
for d in out/kernel/dtb/*.dtb; do up "$d" "/card/onecart/boot/dtb/$(basename "$d")" >/dev/null; done
for c in out/extlinux/*.conf; do up "$c" "/card/onecart/extlinux/$(basename "$c")" >/dev/null; done
up out/extlinux.conf /card/onecart/extlinux/extlinux.conf
oc cmd "ls /card/onecart/model.txt" | tr -d '\r' | grep -q "No such file" && up card/onecart/model.txt /card/onecart/model.txt
echo "== restarting"
oc cmd restart | tr -d '\r' | grep -q "^OK" || oc cmd reset | tr -d '\r' | grep -E "^(OK|ERR)" || true
# the port goes away with the reset and comes back with the new boot's shell
for i in $(seq 1 40); do python -c "import sys; from serial.tools import list_ports; sys.exit(any(p.vid == 0x0525 for p in list_ports.comports()))" && break; sleep 0.5; done
for i in $(seq 1 60); do python -c "import sys; from serial.tools import list_ports; sys.exit(not any(p.vid == 0x0525 for p in list_ports.comports()))" && break; sleep 1; done
sleep 2
oc cmd "cat /card/onecart/log.txt" | tr -d '\r'
oc cmd "log" | tr -d '\r' | grep -E "init up|frontend" || true
