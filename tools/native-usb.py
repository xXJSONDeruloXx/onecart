"""Boot from RAM. The disc copy and cartridge installer write to slot 2."""

import argparse
import re
import time
import zlib
from pathlib import Path

import oc
import serial
from serial.tools.list_ports import comports


def port():
    found = [p.device for p in comports() if (p.vid, p.pid) == (0x0525, 0xA4A7)]
    if len(found) > 1:
        raise RuntimeError("Connect only one OneCart")
    return found[0] if found else None


def command(name, line):
    with serial.Serial(name, 115200, timeout=4, write_timeout=3) as link:
        link.reset_input_buffer()
        link.write(line.encode() + b"\n")
        return link.read_until(b"END\n", 4096)


def serve(link, disc, seconds=85):
    end = time.monotonic() + (2415 if disc else seconds + 50)
    crc = 0
    pending = b""
    total = 0
    started = False
    verified = False
    while time.monotonic() < end:
        line = pending + link.read_until(b"\n", 8192)
        if not line.endswith(b"\n") and len(line) < 8192:
            pending = line
            continue
        pending = b""
        if line == b"NATIVE READY\n" and not started:
            link.write(b"!")
            started = True
        elif not started:
            continue
        elif match := re.fullmatch(rb"PANEL (BGRA|CHUNKS)( early| middle)?\n", line):
            if match.group(1) == b"CHUNKS":
                data = bytearray()
                for _ in range(20):
                    link.write(b"+")
                    part = link.read(15360)
                    if len(part) != 15360:
                        raise OSError("Incomplete panel chunk")
                    data.extend(part)
            else:
                data = link.read(320 * 240 * 4)
            if len(data) != 320 * 240 * 4:
                raise OSError("Incomplete panel frame")
            rgb = bytearray(320 * 240 * 3)
            for i in range(3):
                rgb[i::3] = data[2 - i :: 4]
            suffix = (match.group(2) or b"").decode().replace(" ", "-")
            path = Path(__file__).resolve().parents[1] / "out" / f"panel{suffix}.ppm"
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(b"P6\n320 240\n255\n" + rgb)
            continue
        elif line == b"DISC SIZE\n" and disc:
            link.write(disc.seek(0, 2).to_bytes(8, "little"))
        elif line == b"DISC CRC\n" and disc:
            if total != disc.seek(0, 2):
                raise OSError("Incomplete disc copy")
            link.write(crc.to_bytes(4, "little"))
        elif disc and line == f"Readback {crc:08x} host {crc:08x}\n".encode():
            verified = total == disc.seek(0, 2)
        elif match := re.fullmatch(rb"DISC READ (\d+) (\d+)\n", line):
            offset, size = map(int, match.groups())
            if disc is None or offset != total or not 0 < size <= 1048576 or offset + size > disc.seek(0, 2):
                raise RuntimeError("Invalid disc request")
            disc.seek(offset)
            data = disc.read(size)
            crc = zlib.crc32(data, crc)
            if len(data) != size or link.write(data) != size:
                raise OSError("Short disc read or USB write")
            total += size
            continue
        print(line.decode("ascii", errors="backslashreplace").rstrip(), flush=True)
        if line.startswith(b"NATIVE EXIT "):
            if disc:
                print(f"Served {total} bytes from disc", flush=True)
            return line.strip() == b"NATIVE EXIT 0" and (not disc or verified)
    raise TimeoutError("Trial did not finish")


def boot(image, disc, seconds=85, keys=None, race=False):
    extra = ""
    if not disc:
        if not 10 <= seconds <= 600:
            raise ValueError("Choose a run of 10 to 600 seconds")
        extra = f" trialtime={seconds}"
        if race:
            extra += " trialrace"
        if keys:
            if len(keys) > 230 or not re.fullmatch(r"\d+:\d+:[01](,\d+:\d+:[01])*", keys):
                raise ValueError("Expected vblank:scancode:0|1 entries, at most 230 characters")
            extra += " trialkeys=" + keys
    if disc:
        if disc.seek(0, 2) != 2867822592:
            raise ValueError("Unexpected disc size")
        disc.seek(0)
        if b"SLUS_21050" not in disc.read(4194304):
            raise ValueError("Expected the US SLUS-21050 disc")
    name = port()
    if not name or b"Anbernic RG28XX" not in command(name, "cat /proc/device-tree/model"):
        raise RuntimeError("Expected stock RG28XX OneCart maintenance shell")
    if b"onecart" not in command(name, "cat /proc/version"):
        raise RuntimeError("Unexpected kernel")
    remote = "/native-trial.img"
    oc.put(image, remote)
    answer = command(
        name,
        "kexec "
        + remote
        + " console=tty3 quiet loglevel=0 panic=5 clk_ignore_unused regulator_ignore_unused pd_ignore_unused drm_kms_helper.drm_fbdev_overalloc=300"
        + extra,
    )
    if b"OK loaded" not in answer:
        raise RuntimeError(repr(answer))
    print("Trial loaded", flush=True)
    end = time.monotonic() + 28
    while time.monotonic() < end:
        time.sleep(0.25)
        connected = False
        try:
            if port() != name:
                continue
            with serial.Serial(name, 115200, timeout=1, write_timeout=20) as link:
                if b"NATIVE READY" in link.read_until(b"\n", 256):
                    connected = True
                    # Wait for the next marker so a reconnect cannot lose the acknowledgement.
                    return serve(link, disc, seconds)
        except serial.SerialException:
            if connected:
                raise RuntimeError("USB disconnected before trial result")
            continue
    raise TimeoutError("Trial did not announce itself")


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("image", type=Path)
    args.add_argument("--disc", type=argparse.FileType("rb"))
    args.add_argument("--seconds", type=int)
    motion = args.add_mutually_exclusive_group()
    motion.add_argument("--keys", help="optional scripted SDL inputs for a timed game trial")
    motion.add_argument("--race", action="store_true", help="attempt Single Event using a temporary profile")
    opts = args.parse_args()
    if opts.seconds is None:
        opts.seconds = 195 if opts.race else 85
    if opts.disc and (opts.race or opts.keys):
        args.error("Disc copy and game input options require different trial images")
    raise SystemExit(0 if boot(opts.image, opts.disc, opts.seconds, opts.keys, opts.race) else 1)
