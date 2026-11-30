#!/bin/bash
# Runs the built frontend (out/cart) headless under qemu on this machine: a first run starts the game and saves a state at "power-off", a
# second run must resume from it. Needs a ROM:  ROM=/path/to/game.gba tools/test.sh
set -euo pipefail
cd "$(dirname "$0")/.."
: "${ROM:?ROM=/path/to/game.gba}"
[ -f out/cart ] || { echo "no out/cart: run tools/build.sh first"; exit 1; }
card=$(mktemp -d)
trap 'rm -rf "$card"' EXIT
cp card/onecart.ini "$card/"
cp "$ROM" "$card/"
path() { cygpath -w "$1" 2>/dev/null || echo "$1"; }
run() {
  MSYS_NO_PATHCONV=1 docker run --rm --platform linux/arm64 -e ONECART_HEADLESS=240 -v "$(path "$PWD/out"):/o:ro" -v "$(path "$card"):/card" \
    busybox:1.36 /o/cart /card
  cat "$card/onecart.log"
}
fail() { echo "FAIL: $*"; exit 1; }

echo "== first run"
run | tee "$card/run1.txt"
grep -q "fresh start" "$card/run1.txt" || fail "first run did not start fresh"
grep -q "state -> .*: ok" "$card/run1.txt" || fail "no state saved at power-off"
ls "$card"/*.state >/dev/null || fail "no .state file"

echo "== second run"
run | tee "$card/run2.txt"
grep -q "resumed" "$card/run2.txt" || fail "second run did not resume from the state"
grep -q "state -> .*: ok" "$card/run2.txt" || fail "no state saved at the second power-off"
echo "PASS"
