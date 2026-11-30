#!/bin/bash
# Installs the built firmware on a running OneCart over USB (its maintenance shell) and boots it, keeping saves, states and settings:
# the kernel (both forms), the device tree and extlinux.conf are uploaded and checked, the game saves its state and the handheld
# restarts into the new build. Prints the new boot's log.
#   tools/build.sh && tools/deploy.sh
set -euo pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
oc() { python tools/oc.py "$@"; }
for pair in "out/kernel/Image.lz4:/card/boot/Image.lz4" "out/kernel/Image:/card/boot/Image" "out/kernel/rg28xx.dtb:/card/boot/rg28xx.dtb" \
    "out/extlinux.conf:/card/extlinux/extlinux.conf"; do
  echo "== ${pair%%:*}"
  oc put "${pair%%:*}" "${pair#*:}" | tr -d '\r' | grep -E "^(OK|ERR)"
done
echo "== restarting"
oc cmd restart | tr -d '\r' | grep -q "^OK" || oc cmd reset | tr -d '\r' | grep -E "^(OK|ERR)" || true
# the port goes away with the reset and comes back with the new boot's shell
for i in $(seq 1 40); do python -c "import sys; from serial.tools import list_ports; sys.exit(any(p.vid == 0x0525 for p in list_ports.comports()))" && break; sleep 0.5; done
for i in $(seq 1 60); do python -c "import sys; from serial.tools import list_ports; sys.exit(not any(p.vid == 0x0525 for p in list_ports.comports()))" && break; sleep 1; done
sleep 2
oc cmd "cat /card/onecart.log" | tr -d '\r'
oc cmd "log" | tr -d '\r' | grep -E "init up|frontend" || true
