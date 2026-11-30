"""Takes a picture of a running OneCart's screen over USB (its maintenance shell) and saves it as a PNG, turned the way the player sees it.
  python tools/screenshot.py out/shot.png [rotate]     (rotate: the panel's rotation from onecart.ini, 270 on the RG28XX)
"""
import sys
import time

import serial
from PIL import Image

sys.path.insert(0, __file__.rsplit("/", 1)[0].rsplit("\\", 1)[0])
from oc import wait_port  # noqa: E402

W, H = 480, 640  # the RG28XX panel, portrait


def main():
    out = sys.argv[1]
    rotate = int(sys.argv[2]) if len(sys.argv) > 2 else 270
    port = wait_port(time.time() + 15)
    if not port:
        sys.exit("no OneCart serial port")
    want = W * H * 4
    with serial.Serial(port, 115200, timeout=0.5) as s:
        s.reset_input_buffer()
        s.write(b"cat /dev/fb0\n")
        buf = b""
        deadline = time.time() + 60
        while len(buf) < want and time.time() < deadline:
            buf += s.read(1 << 16)
        time.sleep(0.5)
        s.read(1 << 16)
    if len(buf) < want:
        sys.exit(f"short read: {len(buf)} of {want} bytes")
    img = Image.frombytes("RGBX", (W, H), buf[:want], "raw", "BGRX").convert("RGB")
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
