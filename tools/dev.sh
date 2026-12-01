#!/bin/bash
# Development loop on the RG28XX without touching it: muOS stays on the slot-1 card, OneCart goes on the slot-2 card.
#   tools/dev.sh flash        write out/onecart.img to the slot-2 card (from muOS, over adb)
#   tools/dev.sh boot         muOS -> FEL -> U-Boot from this PC -> OneCart on the slot-2 card; waits for muOS to come back
#   tools/dev.sh fetch        copy the logs and screen.ppm from the slot-2 card's onecart/ into out/
#   tools/dev.sh sh 'cmd'     run a command in muOS
# A debug image (DEBUG_SECONDS=n tools/build.sh) reboots by itself after n seconds of play; the boot ROM then starts muOS again.
set -uo pipefail
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/.."
MUOS=${MUOS_SERIAL:-ac001071d3c287d1e12}
FEL=/c/Users/kurt/sdflash/tools/sunxi-fel.exe
UBOOT=${UBOOT:-out/uboot/fel.bin}
CARD=/dev/mmcblk1
# muOS keeps the card mounted at /mnt/sdcard: every mount goes before the card is read, written or booted
# (and runs unionfs over its ROMS and ports folders, which keeps it busy); whatever still holds it is made read-only before it is let go
UNMOUNT_ALL="sync; for u in \$(grep -o ' /mnt/union/[^ ]*' /proc/mounts); do umount \$u 2>/dev/null || umount -l \$u; done; \
pkill -f 'unionfs /mnt/[s]dcard'; sleep 0.5; \
while grep -q '^${CARD}p1 ' /proc/mounts; do umount ${CARD}p1 2>/dev/null && continue; \
for mp in \$(grep '^${CARD}p1 ' /proc/mounts | cut -d' ' -f2); do mount -o remount,ro \$mp; umount -l \$mp; done; done; \
grep -q '^${CARD}p1 ' /proc/mounts && echo 'card still mounted' >&2; true"
step() { echo "== $(date +%H:%M:%S) $*"; }
m() { adb -s "$MUOS" shell "$1"; }
wait_muos() { for i in $(seq 1 ${1:-90}); do adb -s "$MUOS" get-state 2>/dev/null | grep -q device && return 0; sleep 2; done; return 1; }

case "${1:-}" in
  flash)
    wait_muos || { echo "muOS not on adb"; exit 1; }
    [ "$(m "cat /sys/block/mmcblk1/size" | tr -d '\r')" -lt 20000000 ] || { echo "$CARD is not the small slot-2 card; refusing"; exit 1; }
    # what the player made (battery save, states, volume and brightness in onecart/settings.ini) survives a reflash, as it would an update.
    step "keeping the card's save, states and settings"
    m "$UNMOUNT_ALL; mkdir -p /tmp/oc /mnt/mmc/oc-keep && rm -f /mnt/mmc/oc-keep/*; mount -t vfat ${CARD}p1 /tmp/oc && cp /tmp/oc/*.sav /tmp/oc/*.state* /tmp/oc/onecart/settings.ini /mnt/mmc/oc-keep/ 2>/dev/null; $UNMOUNT_ALL; ls /mnt/mmc/oc-keep" | tr -d '\r'
    step "pushing image"
    adb -s "$MUOS" push out/onecart.img /mnt/mmc/onecart.img >/dev/null
    step "writing it to $CARD"
    m "$UNMOUNT_ALL; dd if=/mnt/mmc/onecart.img of=$CARD bs=4M conv=fsync 2>&1 | tail -1; sync; rm /mnt/mmc/onecart.img; blockdev --rereadpt $CARD 2>/dev/null; true"
    step "restoring them"
    m "sleep 1; $UNMOUNT_ALL; mount -t vfat ${CARD}p1 /tmp/oc && cp /mnt/mmc/oc-keep/*.sav /mnt/mmc/oc-keep/*.state* /tmp/oc/ 2>/dev/null; cp /mnt/mmc/oc-keep/settings.ini /tmp/oc/onecart/ 2>/dev/null; echo restored: && ls /tmp/oc /tmp/oc/onecart | grep -E 'sav|state|ini'; $UNMOUNT_ALL" | tr -d '\r'
    ;;
  boot)
    if ! "$FEL" ver 2>/dev/null | grep -q AWUSBFEX; then
      wait_muos || { echo "muOS not on adb"; exit 1; }
      step "muOS -> FEL"
      m "$UNMOUNT_ALL"; m 'sync; python3 -c "import ctypes,os; os.sync(); ctypes.CDLL(None).syscall(142, 0xfee1dead, 672274793, 0xA1B2C3D4, b\"efex\")"' >/dev/null 2>&1
      for i in $(seq 1 40); do "$FEL" ver 2>/dev/null | grep -q AWUSBFEX && break; sleep 1; done
    fi
    "$FEL" ver | grep -q AWUSBFEX || { step "FEL did not appear"; exit 1; }
    # the debug kernel's console arrives over USB serial: recorded in out/serial.log while OneCart runs
    # SEND="cmd" SEND_AT=s: a shell command for the debug OneCart, s seconds after its console appears
    rm -f out/serial.log; python tools/oc.py log out/serial.log 200 ${SEND:+"${SEND_AT:-10}" "$SEND"} &
    # the hardware watchdog resets to muOS 16 s after its last feed whatever U-Boot, the kernel or OneCart do; U-Boot and init feed it
    "$FEL" writel 0x030090B4 1 && "$FEL" writel 0x030090B8 0xB1 && "$FEL" writel 0x030090B0 0x14AF || { step "could not arm the watchdog"; exit 1; }
    step "U-Boot over FEL"
    "$FEL" -p uboot "$(cygpath -w "$UBOOT" 2>/dev/null || echo "$UBOOT")" || exit 1
    step "OneCart booting from the slot-2 card; waiting for muOS to return (console: out/serial.log)"
    sleep 20
    wait_muos 150 && step "muOS is back" || { step "muOS did not come back"; exit 1; }
    ;;
  wdt-test)
    # muOS -> FEL, arm the watchdog over FEL and load nothing: the board must reset back into muOS by itself
    wait_muos || { echo "muOS not on adb"; exit 1; }
    step "muOS -> FEL"
    m "$UNMOUNT_ALL"; m 'sync; python3 -c "import ctypes,os; os.sync(); ctypes.CDLL(None).syscall(142, 0xfee1dead, 672274793, 0xA1B2C3D4, b\"efex\")"' >/dev/null 2>&1
    for i in $(seq 1 40); do "$FEL" ver 2>/dev/null | grep -q AWUSBFEX && break; sleep 1; done
    "$FEL" ver | grep -q AWUSBFEX || { step "FEL did not appear"; exit 1; }
    "$FEL" writel 0x030090B4 1 && "$FEL" writel 0x030090B8 0xB1 && "$FEL" writel 0x030090B0 0x14AF || exit 1
    step "armed in FEL; waiting for the reset"
    for i in $(seq 1 30); do "$FEL" ver >/dev/null 2>&1 || break; sleep 1; done
    step "FEL gone after ~${i}s"
    wait_muos 90 && step "muOS is back" || { step "muOS did not come back"; exit 1; }
    ;;
  fetch)
    wait_muos || exit 1
    m "mkdir -p /tmp/oc && (mountpoint -q /tmp/oc || mount -t vfat ${CARD}p1 /tmp/oc) && ls -la /tmp/oc" | tr -d '\r'
    for f in log.txt boot-log.txt screen.ppm; do adb -s "$MUOS" pull "/tmp/oc/onecart/$f" "out/$f" >/dev/null 2>&1 && echo "got out/$f"; done
    m "umount /tmp/oc" ;;
  sh) m "$2" ;;
  *) sed -n 2,8p "$0" ;;
esac
