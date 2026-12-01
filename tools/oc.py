"""Talks to a debug OneCart over its USB serial console (g_serial, 0525:a4a7).
  python tools/oc.py log out/serial.log [seconds [at cmd]]   record the console until the port goes away or the time is up; optionally
                                                             send a shell command `at` seconds after the port appeared
  python tools/oc.py cmd 'r 0x030090b0 3'           run one shell command (see src/maintenance.c) and print its answer
  python tools/oc.py cmd 'press menu+x 1500'        press buttons on the running game or menu (a b x y l1 r1 l2 r2 up down left
                                                    right start select menu power volup voldown), held for the milliseconds given
  python tools/oc.py put out/kernel/Image /card/onecart/boot/Image  write a file onto the handheld (checked, atomic)
"""
import sys
import time

import serial
from serial.tools import list_ports


def find_port():
    for p in list_ports.comports():
        if p.vid == 0x0525 and p.pid == 0xA4A7:
            return p.device
    return None


def wait_port(deadline):
    while time.time() < deadline:
        port = find_port()
        if port:
            return port
        time.sleep(0.3)
    return None


def record(path, seconds, at=None, cmd=None):
    deadline = time.time() + seconds
    with open(path, "ab", buffering=0) as out:
        while time.time() < deadline:
            port = wait_port(deadline)
            if not port:
                break
            out.write(f"== {time.strftime('%H:%M:%S')} {port} appeared\n".encode())
            appeared = time.time()
            try:
                with serial.Serial(port, 115200, timeout=0.5, write_timeout=2) as s:
                    while time.time() < deadline:
                        if cmd and time.time() - appeared >= at:
                            out.write(f"== {time.strftime('%H:%M:%S')} sending: {cmd}\n".encode())
                            s.write(cmd.encode() + b"\n")
                            cmd = None
                        data = s.read(4096)
                        if data:
                            out.write(data)
                        elif not find_port():
                            break
            except (serial.SerialException, OSError) as e:
                out.write(f"== {time.strftime('%H:%M:%S')} {port}: {e}\n".encode())
            time.sleep(0.3)
        out.write(f"== {time.strftime('%H:%M:%S')} done\n".encode())


def command(cmd, timeout=15):
    port = wait_port(time.time() + timeout)
    if not port:
        sys.exit("no OneCart serial port")
    with serial.Serial(port, 115200, timeout=0.5, write_timeout=2) as s:
        s.reset_input_buffer()
        s.write(cmd.encode() + b"\n")
        deadline = time.time() + timeout
        buf = b""
        while time.time() < deadline and b"\nEND" not in buf:
            buf += s.read(4096)
        sys.stdout.buffer.write(buf); sys.stdout.flush()


def put(local, remote, timeout=120):
    """Writes a local file onto the handheld (atomically: the old file stays if the transfer is cut)."""
    data = open(local, "rb").read()
    port = wait_port(time.time() + 15)
    if not port:
        sys.exit("no OneCart serial port")
    with serial.Serial(port, 115200, timeout=0.5, write_timeout=30) as s:
        s.reset_input_buffer()
        s.write(f"put {remote} {len(data)}\n".encode())
        time.sleep(0.2)
        for i in range(0, len(data), 1 << 16):
            s.write(data[i:i + (1 << 16)])
        deadline = time.time() + timeout
        buf = b""
        while time.time() < deadline and b"\nEND" not in buf:
            buf += s.read(4096)
    answer = buf.decode("latin1")
    total = 0
    for b in data:
        total = (total * 31 + b) & 0xFFFFFFFF
    sys.stdout.buffer.write(buf); sys.stdout.flush()
    if f"OK {len(data)} bytes sum {total:08x}" not in answer:
        sys.exit(f"put {remote}: no matching confirmation (expected sum {total:08x})")


if __name__ == "__main__":
    if sys.argv[1] == "put":
        put(sys.argv[2], sys.argv[3])
    elif sys.argv[1] == "log":
        record(sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 240,
               float(sys.argv[4]) if len(sys.argv) > 5 else None, sys.argv[5] if len(sys.argv) > 5 else None)
    else:
        command(sys.argv[2])
