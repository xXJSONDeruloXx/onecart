"""Read native cartridge telemetry or return to the original OneCart for one boot."""
import argparse
import runpy
from pathlib import Path

import serial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("status", "stock"))
    action = parser.parse_args().action
    port = runpy.run_path(str(Path(__file__).with_name("native-usb.py")))["port"]()
    if not port:
        raise SystemExit("No OneCart connected")
    with serial.Serial(port, 115200, timeout=2, write_timeout=1) as link:
        link.reset_input_buffer()
        link.write(b"?")
        reply = link.read_until(b"END\n", 1024)
        if not reply.startswith(b"native boot=") or not reply.endswith(b"END\n"):
            link.write(b"\n")  # terminate the query on a stock maintenance shell
            raise SystemExit("No native status reply")
        print(reply[:-4].decode(errors="replace"), end="")
        if action == "stock":
            link.write(b"!")
            link.flush()


if __name__ == "__main__":
    main()
