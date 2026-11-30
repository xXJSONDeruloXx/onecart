"""OneCart's changes to the mGBA core, applied to a fresh checkout (idempotent).

- The ROM's CRC32 is computed on a thread instead of before the first frame: it reads the whole ROM from the card (about 0.4 s for 8 MB),
  and nothing needs it at load time except a Pokemon hack check. Save states store it, and a mismatch on load is only a warning.
"""
import sys

path = sys.argv[1] + "/src/gba/gba.c"
src = open(path, encoding="utf-8").read()
marker = "/* onecart: lazy crc 2 */"
if marker in src:
    sys.exit(0)

old = "\tgba->romCrc32 = doCrc32(gba->memory.rom, gba->pristineRomSize);\n\tif (popcount32(gba->memory.romSize) != 1) {"
new = (
    "\t" + marker + "\n"
    "\t{\n"
    "\t\tpthread_t crcThread;\n"
    "\t\tif (pthread_create(&crcThread, NULL, _onecartCrc, gba)) {\n"
    "\t\t\tgba->romCrc32 = doCrc32(gba->memory.rom, gba->pristineRomSize);\n"
    "\t\t} else {\n"
    "\t\t\tpthread_detach(crcThread);\n"
    "\t\t}\n"
    "\t}\n"
    "\tif (popcount32(gba->memory.romSize) != 1) {"
)
if src.count(old) != 1:
    sys.exit("mgba patch: ROM CRC line not found once")
src = src.replace(old, new)

anchor = "bool GBALoadROM(struct GBA* gba, struct VFile* vf) {"
if src.count(anchor) != 1:
    sys.exit("mgba patch: GBALoadROM not found once")
helper = (
    "#include <pthread.h>\n"
    "#include <unistd.h>\n"
    "static void* _onecartCrc(void* context) {\n"
    "\tstruct GBA* gba = context;\n"
    "\t/* after the first frames, so the game's own reads from the card go first */\n"
    "\tsleep(2);\n"
    "\tgba->romCrc32 = doCrc32(gba->memory.rom, gba->pristineRomSize);\n"
    "\treturn NULL;\n"
    "}\n\n"
)
src = src.replace(anchor, helper + anchor)
open(path, "w", encoding="utf-8", newline="\n").write(src)
print("mgba patched: lazy ROM CRC")
