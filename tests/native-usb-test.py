"""Exercise the host protocol without uploading a kernel or reading a disc."""

import contextlib
import io
import runpy
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
serve = runpy.run_path(str(tools / "native-usb.py"))["serve"]


class Link:
    def __init__(self, *lines):
        self.lines = iter(lines)
        self.out = io.BytesIO()

    def read_until(self, delimiter, limit):
        return next(self.lines)

    def write(self, data):
        return self.out.write(data)

    def read(self, size):
        data = next(self.lines)
        assert len(data) <= size
        return data


class Protocol(unittest.TestCase):
    def test_panel(self):
        original = serve.__globals__["__file__"]
        with tempfile.TemporaryDirectory() as tmp:
            try:
                serve.__globals__["__file__"] = str(
                    Path(tmp) / "tools" / "native-usb.py"
                )
                data = bytes([1, 2, 3, 255]) * (320 * 240)
                link = Link(
                    b"NATIVE READY\n",
                    b"PANEL BGRA early\n",
                    data,
                    b"PANEL CHUNKS middle\n",
                    *([data[:15360]] * 20),
                    b"PANEL BGRA\n",
                    data,
                    b"NATIVE EXIT 0\n",
                )
                self.assertTrue(serve(link, None))
                self.assertEqual(link.out.getvalue(), b"!" + b"+" * 20)
                frame = (Path(tmp) / "out" / "panel.ppm").read_bytes()
                self.assertEqual(
                    frame, b"P6\n320 240\n255\n" + bytes([3, 2, 1]) * (320 * 240)
                )
                for name in ("panel-early.ppm", "panel-middle.ppm"):
                    self.assertEqual(frame, (Path(tmp) / "out" / name).read_bytes())
                with self.assertRaises(OSError):
                    serve(Link(b"NATIVE READY\n", b"PANEL BGRA\n", data[:-1]), None)
            finally:
                serve.__globals__["__file__"] = original

    def test_copy(self):
        data = b"abc"
        crc = zlib.crc32(data)
        link = Link(
            b"NATIVE READY\n",
            b"DISC SIZE\n",
            b"DISC RE",
            b"AD 0 2\n",
            b"DISC READ 2 1\n",
            b"DISC CRC\n",
            f"Readback {crc:08x} host {crc:08x}\n".encode(),
            b"NATIVE EXIT 0\n",
        )
        self.assertTrue(serve(link, io.BytesIO(data)))
        self.assertEqual(
            link.out.getvalue(),
            b"!" + len(data).to_bytes(8, "little") + data + crc.to_bytes(4, "little"),
        )

    def test_invalid_range(self):
        for request in (
            b"DISC READ 1 1\n",
            b"DISC READ 0 5\n",
            b"DISC READ 0 0\n",
            b"DISC CRC\n",
        ):
            with self.assertRaises((IOError, RuntimeError)):
                serve(Link(b"NATIVE READY\n", request), io.BytesIO(b"abc"))

    def test_exit(self):
        self.assertFalse(
            serve(Link(b"NATIVE READY\n", b"NATIVE EXIT 0\n"), io.BytesIO(b"x"))
        )
        self.assertFalse(serve(Link(b"NATIVE READY\n", b"NATIVE EXIT 9\n"), None))
        self.assertTrue(serve(Link(b"NATIVE READY\n", b"N", b"ATIVE EXIT 0\n"), None))


if __name__ == "__main__":
    with contextlib.redirect_stdout(io.StringIO()):
        unittest.main()
