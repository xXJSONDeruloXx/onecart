#!/usr/bin/env python3
"""Writes a tiny GBA test program (no game, no Nintendo data) for tools/test.sh and CI: it declares battery-backed SRAM and keeps
writing a counter to it, so the frontend's battery save and state paths both run.
   mkrom.py out.gba"""
import struct
import sys

rom = bytearray(0x1000)
# ARM: entry at 0 jumps over the header to 0xC0
code = [
    0xEA00002E,  # b 0xC0
]
loop = [
    0xE3A0040E,  # mov r0, #0x0E000000   (SRAM)
    0xE3A01000,  # mov r1, #0
    0xE2811001,  # add r1, r1, #1
    0xE5C01000,  # strb r1, [r0]
    0xEAFFFFFC,  # b (add)
]
struct.pack_into("<I", rom, 0, code[0])
for i, w in enumerate(loop):
    struct.pack_into("<I", rom, 0xC0 + i * 4, w)
rom[0xA0:0xAC] = b"ONECARTTEST\0"
rom[0xAC:0xB0] = b"OCTE"
rom[0xB0:0xB2] = b"00"
rom[0xB2] = 0x96
rom[0xBD] = (-(sum(rom[0xA0:0xBD]) + 0x19)) & 0xFF
# the core picks the save type from this marker
rom[0x200:0x209] = b"SRAM_V113"
open(sys.argv[1], "wb").write(bytes(rom))
