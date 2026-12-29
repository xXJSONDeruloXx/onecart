"""Check race measurements without starting a trial."""

import runpy
import unittest
from pathlib import Path

summarize = runpy.run_path(
    str(Path(__file__).resolve().parents[1] / "tools/native-results.py")
)["summarize"]


def race():
    yield "codec: playback 25 volume 0/20"
    yield "[b3live] segment 1: first race frame shows poll 3694"
    for i in range(4):
        yield f"native_play: VBlank {7200 + i * 600}: 30.0 VBlanks/s over the last 600 (20.00 s wall; 0 fallback calls)"
        yield f"panel {3000 + i * 480} after {120000 + i * 20000} ms, hash=ab{i} lit=4501"
    yield "native_play: main: ended (--quit-after)"
    yield "panel 6000 after 183000 ms, hash=ab3 lit=4501"
    yield "[b3live] window race frames: 2000, 61.2 fps; ms p50"
    yield "[b3live] window race motion: 1990 frames; time; held 10 frames"
    yield "NATIVE EXIT 0"


class Results(unittest.TestCase):
    def test_window(self):
        self.assertEqual(
            summarize(race()),
            "race 24.0 FPS, driving 24.0 FPS, 30.0 VBlanks/s, "
            "10/1990 held, 3/3 distinct samples, muted throughout=True",
        )

    def test_muted(self):
        lines = list(race())
        lines[1:1] = ["volume 1/20 applied=1", "volume 0/20 applied=1"]
        self.assertIn("muted throughout=False", summarize(lines))

    def test_invalid(self):
        for lines in (
            list(race())[:-1],
            [line for line in race() if "7800:" not in line],
            [line.replace("lit=4501", "lit=0") for line in race()],
        ):
            with self.assertRaises(ValueError):
                summarize(lines)


if __name__ == "__main__":
    unittest.main()
