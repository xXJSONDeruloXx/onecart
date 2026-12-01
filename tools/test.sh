#!/bin/bash
# Runs the built frontend (out/cart) headless under qemu on this machine and checks what a cartridge promises:
#  - a first run starts fresh and saves a state at "power-off"; every later run resumes from it (several power cycles)
#  - the battery save reaches the card
#  - a corrupted or cut-off state is refused, the game starts from its battery save, and power-off writes a good state again
#  - a state that cannot be written is reported, leaves no temporary file and does not stop the power-off
#  - a hand-edited settings.ini with nonsense in it is read safely, and written back with its comments and in range
#  - the card's root holds only the game and its saves: settings, logs and the rest are in onecart/
#  - an update zip in the card's root is installed into onecart/ and deleted; a damaged one, or one reaching outside onecart/boot and
#    onecart/extlinux, writes nothing
#  - no ROM: the gameless screen; a game on a second card (slot 2) runs from there, its saves beside it
# ROM defaults to a generated test program (tools/mkrom.py); a real game works too:  ROM=/path/to/game.gba tools/test.sh
set -euo pipefail
cd "$(dirname "$0")/.."
[ -f out/cart ] || { echo "no out/cart: run ONLY=userspace tools/build.sh first"; exit 1; }
BUSYBOX=busybox:1.36@sha256:73aaf090f3d85aa34ee199857f03fa3a95c8ede2ffd4cc2cdb5b94e566b11662
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
card=$work/card slot2=$work/slot2
mkdir -p "$card" "$slot2"
if [ -z "${ROM:-}" ]; then
  python3 tools/mkrom.py "$work/OneCart Test.gba" 2>/dev/null || python tools/mkrom.py "$work/OneCart Test.gba"
  ROM="$work/OneCart Test.gba"
  generated=1
fi
cp -r card/onecart "$card/"
ini=$card/onecart/settings.ini
cp "$ROM" "$card/"
name=$(basename "$ROM")
base=${name%.*}
path() { cygpath -w "$1" 2>/dev/null || echo "$1"; }
# on Linux the card's files must stay this user's, so the checks below can replace them
user=()
[ "$(uname -s)" = Linux ] && user=(--user "$(id -u):$(id -g)")
# one power cycle: frames, then the power-off path; prints the frontend's log. Under heavy load qemu has been seen (about once in a
# hundred runs) to keep the process alive after the frontend finished; a run gets two minutes, and the checks read the log.
run() {
  local name=onecart-test-$$-$RANDOM
  MSYS_NO_PATHCONV=1 docker run -d --name $name "${user[@]}" --platform linux/arm64 -e ONECART_HEADLESS=${FRAMES:-240} \
    -v "$(path "$PWD/out"):/o:ro" -v "$(path "$card"):/card" -v "$(path "$slot2"):/slot2" $BUSYBOX /o/cart /card "$@" >/dev/null
  for _ in $(seq 1 120); do
    [ "$(docker inspect -f '{{.State.Running}}' $name)" = false ] && break
    sleep 1
  done
  [ "$(docker inspect -f '{{.State.Running}}' $name)" = false ] || { echo "(the container outlived its run: stopped)" >&2; docker kill $name >/dev/null; }
  docker rm -f $name >/dev/null 2>&1 || true
  cat "$card/onecart/log.txt"
}
fail() { echo "FAIL: $*"; exit 1; }
has() { grep -q "$1" "$work/log" || fail "$2"; }
lacks() { ! grep -q "$1" "$work/log" || fail "$2"; }
no_tmp() { ! ls "$1"/*.tmp >/dev/null 2>&1 || fail "temporary file left on the card: $(ls "$1"/*.tmp)"; }

echo "== first run"
run > "$work/log"; cat "$work/log"
has "fresh start" "first run did not start fresh"
has "state -> .*: ok" "no state saved at power-off"
[ -s "$card/$base.state" ] || fail "no .state file"
no_tmp "$card"

echo "== power cycles: each run resumes, and the game's play time adds up across them"
played() { grep " $name\$" "$card/onecart/playtime.txt" 2>/dev/null | cut -d' ' -f1; }
before=$(played)
for i in 1 2 3; do
  run > "$work/log"
  has "resumed" "run $i did not resume from the state"
  has "state -> .*: ok" "run $i saved no state at power-off"
done
no_tmp "$card"
after=$(played)
echo "play time: ${before:-none} -> ${after:-none} s"
[ -n "$after" ] && [ "$after" -gt "${before:-0}" ] || fail "the play time did not add up across power cycles"

if [ -n "${generated:-}" ]; then
  echo "== battery save"
  [ -s "$card/$base.sav" ] || fail "no .sav on the card"
  lacks "battery save -> " "a battery save failed"
fi

echo "== a corrupted state"
cp "$card/$base.state" "$work/good.state"
head -c 4096 /dev/urandom > "$card/$base.state"
run > "$work/log"; grep -E "state|start|resumed" "$work/log"
lacks "resumed" "resumed from a corrupted state"
has "state -> .*: ok" "no good state written after the corrupted one"
run > "$work/log"
has "resumed" "the state written after a corrupted one does not resume"

echo "== a cut-off state"
head -c 1000 "$work/good.state" > "$card/$base.state"
run > "$work/log"
lacks "resumed" "resumed from a cut-off state"
has "state -> .*: ok" "no good state written after the cut-off one"

echo "== a state that cannot be written"
rm "$card/$base.state"
mkdir "$card/$base.state" && touch "$card/$base.state/x"
run > "$work/log"; grep -E "state ->|finished" "$work/log"
has "state -> .*\.state: Is a directory" "the failed state write was not reported"
has "finished after" "the power-off did not finish after a failed write"
no_tmp "$card"
rm -rf "$card/$base.state"

echo "== a hand-edited settings.ini with nonsense in it"
cat > "$ini" <<'EOF'
# my notes
volume = 999
brightness = -4
rotate = sideways
scale_fill = 12
this line means nothing
ghosting=7
autosave_minutes = 0
EOF
run > "$work/log"
has "fresh start\|resumed" "the game did not start with a bad settings.ini"
grep -qx "volume = 20" "$ini" || fail "volume not brought into range: $(cat "$ini")"
grep -qx "brightness = 1" "$ini" || fail "brightness not brought into range"
grep -qx "ghosting = 3" "$ini" || fail "ghosting not brought into range"
grep -qx "# my notes" "$ini" && grep -qx "this line means nothing" "$ini" || fail "lines of the player's own were lost"
cp card/onecart/settings.ini "$ini"

echo "== the card's root: the game and its saves only"
stray=$(cd "$card" && ls -A | grep -v -x -e onecart -e "$name" -e "$base.sav" -e "$base.state" -e "$base.state.1" || true)
[ -z "$stray" ] || fail "OneCart left files in the card's root: $stray"
[ -f "$card/onecart/log.txt" ] || fail "no onecart/log.txt"

# an update zip as a release makes them (stored), of small files whose content is "new <name>"
cat > "$work/mkzip.py" <<'EOF'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_STORED) as z:
    for n in sys.argv[2:]:
        z.writestr(n, "new " + n)
EOF
mkzip() { python3 "$work/mkzip.py" "$@" 2>/dev/null || python "$work/mkzip.py" "$@"; }
upd=$card/onecart-v9.9.9.update.zip

echo "== an update in the card's root: checked, installed into onecart/, deleted; the next power-on plays"
mkzip "$upd" onecart/boot/Image.lz4 onecart/extlinux/test.conf
run > "$work/log"; grep "update" "$work/log"
has "update: 2 files installed" "the update was not installed"
grep -qx "new onecart/boot/Image.lz4" "$card/onecart/boot/Image.lz4" || fail "onecart/boot/Image.lz4 not replaced"
[ ! -e "$upd" ] || fail "the update zip was left in the card's root"
no_tmp "$card/onecart/boot"
run > "$work/log"
has "resumed" "the game did not resume after the update"

echo "== a damaged update: nothing written, renamed to .failed, the game plays"
mkzip "$upd" onecart/boot/Image.lz4
python3 -c "import sys; p=sys.argv[1]; b=open(p,'rb').read(); open(p,'wb').write(b.replace(b'new onecart', b'NEW onecart'))" "$upd" 2>/dev/null ||
  python -c "import sys; p=sys.argv[1]; b=open(p,'rb').read(); open(p,'wb').write(b.replace(b'new onecart', b'NEW onecart'))" "$upd"
run > "$work/log"; grep "update" "$work/log"
has "is damaged" "a damaged update was not refused"
grep -qx "new onecart/boot/Image.lz4" "$card/onecart/boot/Image.lz4" || fail "a damaged update changed onecart/boot/Image.lz4"
[ -e "$upd.failed" ] && [ ! -e "$upd" ] || fail "the damaged update was not renamed to .failed"
has "resumed" "the game did not play after a damaged update"
rm "$upd.failed"

echo "== an update that would write outside onecart/boot and onecart/extlinux: refused"
cp "$card/onecart/settings.ini" "$work/settings.before"
mkzip "$upd" onecart/boot/Image.lz4 onecart/settings.ini
run > "$work/log"; grep "update" "$work/log"
has "outside onecart/boot" "an update writing settings.ini was not refused"
cmp -s "$card/onecart/settings.ini" "$work/settings.before" || fail "a refused update changed settings.ini"
rm "$upd.failed"

echo "== no ROM: the gameless screen"
mkdir "$work/away" && mv "$card/$name" "$work/away/"
run > "$work/log"
has "headless: gameless screen drawn" "no gameless screen without a ROM"

echo "== a game on a second card (slot 2): it runs from there, its saves beside it; settings and the log stay on the system card"
cp "$work/away/$name" "$slot2/"
run /slot2 > "$work/log"
has "rom /slot2/" "the game was not taken from the second card"
has "fresh start" "the second card's game did not start fresh"
[ -s "$slot2/$base.state" ] || fail "no .state on the second card"
[ ! -e "$slot2/onecart" ] || fail "settings or log written to the second card"
echo "PASS"
