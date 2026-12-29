#!/bin/bash
# Write only an ordinary image file in the build output. The SD card is never mounted.
set -euo pipefail
cd /build
test -f /disc.iso
test ! -e /w/out/onecart-b3.img
mkdir staging
tar xf /w/out/burnout3-local.tar -C staging
cp /disc.iso staging/onecart-b3/game.iso
# 3.5 GiB ext4 with a 1 MiB MBR gap. PID 1 selects partition 3.
truncate -s 3584M data.ext4
mkfs.ext4 -q -F -m 0 -L ONECART -d staging data.ext4
e2fsck -fn data.ext4
debugfs -R 'dump /onecart-b3/game.iso /build/check.iso' data.ext4
cmp check.iso /disc.iso
python3 - <<'PY'
import os, shutil, struct
mbr = bytearray(1048576)
mbr[440:444] = os.urandom(4)
struct.pack_into("<B3sB3sII", mbr, 446 + 2*16, 0, bytes.fromhex("202100"), 0x83,
                 bytes.fromhex("feffff"), 2048, os.stat("data.ext4").st_size // 512)
mbr[510:512] = bytes.fromhex("55aa")
with open("/w/out/onecart-b3.img.partial", "xb") as out, open("data.ext4", "rb") as data:
    out.write(mbr)
    shutil.copyfileobj(data, out, 4*1024*1024)
    out.flush()
    os.fsync(out.fileno())
os.rename("/w/out/onecart-b3.img.partial", "/w/out/onecart-b3.img")
PY
echo "Slot 2 image ready in out/onecart-b3.img"
