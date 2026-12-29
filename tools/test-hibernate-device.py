"""Restart an attached development lab and check session continuity over USB."""
import argparse
import re
import time
from pathlib import Path

import serial
import oc


def query(port, path, restart=False):
    if oc.find_port() != port:
        raise RuntimeError("development port changed")
    with serial.Serial(port, 115200, timeout=3, write_timeout=2) as link:
        link.reset_input_buffer()
        link.write(b"?")
        data = link.read_until(b"END\n", 4096)
        path.write_bytes(data)
        frames = re.findall(rb"live frame=(\d+) session=([0-9a-f]+) fps=([0-9.]+)", data)
        if not data.endswith(b"END\n") or not frames:
            raise RuntimeError("no live lab response")
        if restart:
            link.write(b"cycle\n")
            link.flush()
            time.sleep(.2)
        return data, frames[-1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--count", type=int, default=1, choices=range(1, 11))
    args = parser.parse_args()
    root = Path("out/hibernate/h700") / time.strftime("cycles-%Y%m%d-%H%M%S")
    root.mkdir(parents=True)
    print(root)
    for i in range(args.count):
        _, (before, session, _) = query(args.port, root / f"{i}-before.txt", True)
        start = time.monotonic()
        while oc.find_port() == args.port:
            if time.monotonic() - start > 10:
                raise RuntimeError("USB never disconnected, check oclab.dev=1")
            time.sleep(.1)
        # Allow the temporary restore kernel to come and go before opening USB.
        time.sleep(10)
        if oc.wait_port(time.time() + 15) != args.port:
            raise RuntimeError("USB did not return")
        data, (after, resumed, fps) = query(args.port, root / f"{i}-after.txt")
        panel = re.findall(rb"panel frame=(\d+) session=([0-9a-f]+) reset_ms=(\d+)", data)
        if not panel or panel[-1][1] != session or resumed != session or not (
                int(before) < int(panel[-1][0]) <= int(after)):
            raise RuntimeError("no new panel write from the original session")
        commits = re.findall(rb"stop to commit ms (\d+)", data)
        if not commits or b" restored " not in data.split(b"cycle request")[-1]:
            raise RuntimeError("missing save or restore evidence")
        print(f"{i+1}: session {session.decode()} frame {int(panel[-1][0])} "
              f"commit {int(commits[-1])} ms resume {int(panel[-1][2])} ms "
              f"latest {float(fps):.1f} fps")


if __name__ == "__main__":
    main()
