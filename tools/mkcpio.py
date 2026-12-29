#!/usr/bin/env python3
"""Writes the initramfs as a newc cpio (the kernel embeds and compresses it): /init, /cart, the mount points and /dev/console.
   mkcpio.py out.cpio init cart [library ...]
   Use - for cart when the firmware loads the executable from the card."""
import os
import stat
import sys

out, init, cart = sys.argv[1:4]
entries = []  # (name, mode, data, rdev)
for d in ("dev", "proc", "sys", "card"):
    entries.append((d, stat.S_IFDIR | 0o755, b"", (0, 0)))
entries.append(("dev/console", stat.S_IFCHR | 0o600, b"", (5, 1)))
for name, src in (("init", init), ("cart", cart)):
    if name == "cart" and src == "-":
        continue
    entries.append((name, stat.S_IFREG | 0o755, open(src, "rb").read(), (0, 0)))


if sys.argv[4:]:
    entries.append(("lib", stat.S_IFDIR | 0o755, b"", (0, 0)))
    for path in sys.argv[4:]:
        with open(path, "rb") as f:
            entries.append(("lib/" + os.path.basename(path), stat.S_IFREG | 0o755, f.read(), (0, 0)))


def header(ino, name, mode, size, rdev):
    fields = [ino, mode, 0, 0, 1, 0, size, 0, 0, rdev[0], rdev[1], len(name) + 1, 0]
    return b"070701" + b"".join(b"%08X" % f for f in fields)


def pad(n):
    return b"\0" * ((4 - n % 4) % 4)


blob = bytearray()
for ino, (name, mode, data, rdev) in enumerate(entries, 1):
    h = header(ino, name, mode, len(data), rdev) + name.encode() + b"\0"
    blob += h + pad(len(h)) + data + pad(len(data))
t = header(0, "TRAILER!!!", 0, 0, (0, 0)) + b"TRAILER!!!\0"
blob += t + pad(len(t))
open(out, "wb").write(bytes(blob))
print("initramfs %s: %d bytes" % (out, os.path.getsize(out)))
