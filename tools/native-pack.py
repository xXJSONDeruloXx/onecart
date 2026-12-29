"""Collect the ARM64 trial's linked runtime, including dlopened drivers."""

import re
import shutil
import subprocess
import sys
from pathlib import Path

root = Path(sys.argv[1])
libs = root / "lib"
search = [Path("/build/sdk/lib"), Path("/usr/lib/aarch64-linux-gnu")]
pending = [
    root / "cart",
    libs / "libvulkan_panfrost.so",
    libs / "libvulkan.so.1",
    libs / "libgbm.so.1",
    libs / "libdrm.so.2",
    libs / "libudev.so.1",
]
if (libs / "panel.so").exists():
    pending.append(libs / "panel.so")
if (root / "native_play").exists():
    pending += [root / "native_play", libs / "libb3render.so"]
seen = set()
while pending:
    path = pending.pop()
    if path in seen:
        continue
    seen.add(path)
    if not path.exists():
        src = next((d / path.name for d in search if (d / path.name).exists()), None)
        if not src:
            raise SystemExit(f"Missing dependency {path.name}")
        shutil.copyfile(src, path)
        path.chmod(0o755)
    headers = subprocess.check_output(["aarch64-linux-gnu-readelf", "-d", path], text=True)
    pending.extend(libs / name for name in re.findall(r"NEEDED.*\[(.*?)\]", headers))
shutil.copyfile("/usr/share/vulkan/icd.d/panfrost_icd.json", root / "panfrost.json")
