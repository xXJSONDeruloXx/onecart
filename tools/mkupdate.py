# Builds an update zip for a OneCart card: the onecart/boot/ and onecart/extlinux/ folders of a card image. Copied into the card's root, the
# handheld installs it at the next power-on (src/update.c); extracted onto the CART drive, it does the same by hand. Stored, not
# compressed: the handheld reads it without an inflater.
#   python3 tools/mkupdate.py <card folder> <out.zip>
import os, sys, zipfile
src, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
    for top in ("onecart/boot", "onecart/extlinux"):
        for root, dirs, files in os.walk(os.path.join(src, top)):
            dirs.sort()
            for f in sorted(files):
                p = os.path.join(root, f)
                z.write(p, os.path.relpath(p, src))
print(out, len(zipfile.ZipFile(out).namelist()), "files")
