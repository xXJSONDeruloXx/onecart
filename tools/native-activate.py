"""First installation on an RG28XX after the slot-2 cartridge passed a RAM boot."""
from pathlib import Path
import re
import runpy

import oc

out = Path(__file__).resolve().parents[1] / "out"
usb = runpy.run_path(str(Path(__file__).with_name("native-usb.py")))
port = usb["port"]()


def read(command):
    reply = usb["command"](port, command)
    if not reply.endswith(b"END\n") or b"ERR " in reply:
        raise RuntimeError(repr(reply))
    return reply[:-4]


def put(file, dest):
    oc.put(out / file, "/card/onecart/" + dest)
    if (out / file).stat().st_size < 4000 and read("cat /card/onecart/" + dest) != (out / file).read_bytes():
        raise RuntimeError("Readback failed for " + dest)


if not port or b"Anbernic RG28XX" not in read("cat /proc/device-tree/model"):
    raise SystemExit("Expected RG28XX")
if b"onecart" not in read("cat /proc/version"):
    raise SystemExit("Expected OneCart")
for directory, file in [("", b"model.before-native.txt"), ("/boot", b"Native.lz4"), ("/extlinux", b"ocnative.conf")]:
    if file.lower() in read("ls /card/onecart" + directory).lower().splitlines():
        raise SystemExit(f"Already staged {file!r}, inspect before continuing")
model = read("cat /card/onecart/model.txt")
if not re.search(rb"^ *model=rg28xx *\r?$", model, re.M):
    raise SystemExit("Unexpected model selection")
config = read("cat /card/onecart/extlinux/rg28xx.conf")
if config.count(b"/onecart/boot/Image.lz4") != 1 or config.count(b"onecart.boot=lz4") != 1:
    raise SystemExit("Unexpected boot entry")
(out / "model.before-native.txt").write_bytes(model)
(out / "ocnative.conf").write_bytes(config.replace(b"/onecart/boot/Image.lz4", b"/onecart/boot/Native.lz4")
                                  .replace(b"onecart.boot=lz4", b"onecart.boot=lz4 onecart.native=card"))
(out / "model.native.txt").write_bytes(b"model=ocnative\n")
put("Native.lz4", "boot/Native.lz4")
put("ocnative.conf", "extlinux/ocnative.conf")
put("model.before-native.txt", "model.before-native.txt")
put("model.native.txt", "model.txt")
print(read("restart"))
