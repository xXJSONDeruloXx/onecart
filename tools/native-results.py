"""Compare OneCart --race logs from the same Single Event input script."""

import argparse
import itertools
import re
from pathlib import Path


def summarize(lines):
    active = False
    race = []
    racing = False
    held = "unknown"
    levels = []
    completed = False
    samples = []
    spans = []
    for line in lines:
        if line.startswith(("codec: playback", "volume ")):
            levels.append(" 0/20" in line and "applied=0" not in line)
        if m := re.match(
            r"native_play: VBlank (\d+): .*last 600 \(([\d.]+) s wall", line
        ):
            tick = int(m[1])
            if active:
                spans.append((tick, float(m[2])))
            active = 7200 <= tick < 9000
        if "segment 1: first race frame" in line:
            racing = True
        if "native_play: main: ended" in line:
            racing = False
        if racing and (
            m := re.match(r"panel (\d+) after (\d+) ms, hash=(\w+) lit=(\d+)", line)
        ):
            race.append((int(m[1]), int(m[2]), m[3], int(m[4])))
            if active:
                samples.append(race[-1])
        if m := re.search(
            r"window race motion: (\d+) frames; .*held (\d+) frames", line
        ):
            held = f"{m[2]}/{m[1]}"
        if line.strip() == "NATIVE EXIT 0":
            completed = True
    if not completed or len(samples) < 2 or [t for t, _ in spans] != [7800, 8400, 9000]:
        raise ValueError("incomplete race or missing VBlank markers")
    if any(b[1] <= a[1] or b[0] <= a[0] for a, b in itertools.pairwise(race)) or any(
        s[3] < 500 for s in race
    ):
        raise ValueError("blank panel or invalid frame counters")

    def fps(window):
        first, last = window[0], window[-1]
        return 1000 * (last[0] - first[0]) / (last[1] - first[1])

    if any(duration <= 0 for _, duration in spans):
        raise ValueError("invalid VBlank timing")
    rate = 1800 / sum(duration for _, duration in spans)
    distinct = len({s[2] for s in samples})
    return (
        f"race {fps(race):.1f} FPS, driving {fps(samples):.1f} FPS, {rate:.1f} VBlanks/s, "
        f"{held} held, {distinct}/{len(samples)} distinct samples, "
        f"muted throughout={bool(levels) and all(levels)}"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs="+")
    failed = False
    for path in parser.parse_args().logs:
        try:
            with path.open(encoding="utf-8", errors="replace") as f:
                print(path.name, summarize(f))
        except (ValueError, OSError) as error:
            print(path.name, error)
            failed = True
    raise SystemExit(int(failed))
