"""Make the private slot 2 image from the player's US disc dump."""
import argparse
import re
import subprocess
from pathlib import Path

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("iso", type=Path, help="SLUS-21050 ISO")
args = parser.parse_args()
iso = args.iso.resolve(strict=True)
with iso.open("rb") as disc:
    if iso.stat().st_size != 2867822592 or b"SLUS_21050" not in disc.read(4194304):
        parser.error("Expected an uncompressed US SLUS-21050 ISO (2867822592 bytes)")
out = root / "out"
out.mkdir(exist_ok=True)
if any((out / f).exists() for f in ("onecart-b3.img", "onecart-b3.img.partial")):
    parser.error("Move the old slot 2 image or partial out of out/ before starting")
image = re.search(r"^IMAGE=(\S+)$", (root / "tools/build.sh").read_text(), re.M)[1]
run = ["docker", "run", "--rm", "-v", f"{root}:/w:ro", "-v", f"{out}:/w/out", "-v", "/build"]
if not (out / "burnout3-local.tar").exists():
    rev = re.search(r"^rev=([0-9a-f]{40})$", (root / "tools/native-port.sh").read_text(), re.M)[1]
    subprocess.run(run + [image, "bash", "-ec",
        "bash /w/tools/native-deps.sh && git init /port && "
        f"git -C /port fetch --depth=1 https://github.com/u0rhs/burnout3-native.git {rev} && "
        "git -C /port checkout --detach FETCH_HEAD && bash /w/tools/native-port.sh && "
        "bash /w/tools/native-cartridge.sh"], check=True)
subprocess.run(run + ["--mount", f"type=bind,src={iso},dst=/disc.iso,readonly", image, "bash", "-ec",
    "apt-get update -qq && apt-get install -y --no-install-recommends e2fsprogs python3 && "
    "bash /w/tools/native-image.sh"], check=True)
