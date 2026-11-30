"""Takes a picture of a running OneCart's screen over USB (its maintenance shell) and saves it as a PNG, turned the way the player sees it.
  python tools/screenshot.py out/shot.png [rotate]     (rotate: how the picture is turned onto the panel, 270 on the RG28XX, 0 on
  landscape panels; by default 270 for a portrait panel and 0 otherwise)
"""
import re
import sys
import time

import serial
from PIL import Image

sys.path.insert(0, __file__.rsplit("/", 1)[0].rsplit("\\", 1)[0])
from oc import wait_port  # noqa: E402



def main():
    out = sys.argv[1]
    port = wait_port(time.time() + 15)
    if not port:
        sys.exit("no OneCart serial port")
    with serial.Serial(port, 115200, timeout=0.5) as s:
        s.reset_input_buffer()
        # (whatever an earlier, cut-short dump left queued is drained first)
        while s.read(1 << 16):
            pass

        def ask(cmd):
            s.write(cmd.encode() + b"\n")
            reply, deadline = b"", time.time() + 5
            while b"END" not in reply and time.time() < deadline:
                reply += s.read(1 << 12)
            pair = re.search(r"(\d+),(\d+)", reply.decode(errors="replace"))
            if not pair:
                sys.exit(f"no answer to {cmd}")
            return int(pair.group(1)), int(pair.group(2))

        # the framebuffer holds several pages; the one on the panel is at the pan offset
        W, vh = ask("cat /sys/class/graphics/fb0/virtual_size")
        _, yoffset = ask("cat /sys/class/graphics/fb0/pan")
        H = vh // 3 if vh % 3 == 0 and vh // 3 in (480, 640, 720) else vh
        rotate = int(sys.argv[2]) if len(sys.argv) > 2 else (270 if H > W else 0)
        want = W * H * 4
        skip = yoffset * W * 4
        s.reset_input_buffer()
        s.write(b"cat /dev/fb0\n")
        buf = b""
        deadline = time.time() + 60
        while len(buf) < skip + want and time.time() < deadline:
            buf += s.read(1 << 16)
        # the device sends every page of the framebuffer: the rest is read and dropped, or it would land in the next command's reply
        while s.read(1 << 16) and time.time() < deadline + 120:
            pass
    if len(buf) < skip + want:
        sys.exit(f"short read: {len(buf)} of {skip + want} bytes")
    img = Image.frombytes("RGBX", (W, H), buf[skip:skip + want], "raw", "BGRX").convert("RGB")
    # the frontend draws landscape (lx, ly) at panel (ly, H-1-lx) for 270: turning the panel picture back gives what the player sees
    if rotate == 270:
        img = img.transpose(Image.Transpose.ROTATE_270)
    elif rotate == 90:
        img = img.transpose(Image.Transpose.ROTATE_90)
    elif rotate == 180:
        img = img.transpose(Image.Transpose.ROTATE_180)
    img.save(out)
    print(out)


if __name__ == "__main__":
    main()
