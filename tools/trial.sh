#!/bin/bash
# Boots the built kernel on a running OneCart without installing it: uploaded as boot/Image.trial and started with kexec from the running
# system (the game saves first). It returns to the kernel on the card by itself after a minute (onecart.trial), and if it hangs the watchdog
# resets into it. Prints when init and the first frame came, and the slowest initcalls (INITCALLS=1 adds initcall_debug to the command
# line; EXTRA="..." appends more).
#   tools/build.sh && tools/trial.sh            then, if it is good: tools/deploy.sh
set -euo pipefail
cd "$(dirname "$0")/.."
export MSYS_NO_PATHCONV=1
oc() { python tools/oc.py "$@"; }
waitback() {
  python -c "
import time
from serial.tools import list_ports
has = lambda: any(p.vid == 0x0525 for p in list_ports.comports())
t = time.time()
while has() and time.time() - t < 30: time.sleep(0.2)
t = time.time()
while not has() and time.time() - t < 90: time.sleep(0.2)
"
  sleep 5
}
oc put out/kernel/Image /card/onecart/boot/Image.trial | tr -d '\r' | grep -E "^(OK|ERR)"
cmdline=$(grep -m1 APPEND out/extlinux.conf | sed "s/^ *APPEND //; s/ onecart.boot=[a-z0-9]*//")
[ -n "${INITCALLS:-}" ] && cmdline="$cmdline initcall_debug log_buf_len=1M"
cmdline="$cmdline ${EXTRA:-} onecart.trial"
oc cmd "kexec /card/onecart/boot/Image.trial $cmdline" | tr -d '\r' | head -1
waitback
oc cmd "cat /proc/version" | tr -d '\r' | head -1 | cut -c1-110
oc cmd log | tr -d '\r' | grep "init up" || echo "no init log: the trial did not come up (the watchdog will have reset into the card's kernel)"
oc cmd "cat /card/onecart/log.txt" | tr -d '\r' | grep -E "resumed|first frame|sound ready"
if [ -n "${INITCALLS:-}" ]; then
  oc cmd dmesg | tr -d '\r' | grep -o "initcall [^ ]* returned [-0-9]* after [0-9]* usecs" | awk '{print $6, $2}' | sort -rn | head -15
fi
oc cmd "rm /card/onecart/boot/Image.trial" >/dev/null
# the trial ends itself a minute after it started; this waits for the handheld to be back on the card's kernel
echo "== waiting for the return to the card's kernel"
waitback
oc cmd "cat /proc/version" | tr -d '\r' | head -1 | cut -c1-110
