#!/bin/bash
# Builds the release files into out/rel: the card images and update zips, named so GitHub (which lists release files alphabetically)
# shows them in the order people need them, then SHA256SUMS:
#   onecart-<v>.img.xz  onecart-<v>.update.zip  onecart-<v>_ddr3.img.xz  onecart-<v>_ddr3.update.zip  SHA256SUMS
#   tools/release.sh v0.2.4        (then: gh release create v0.2.4 out/rel/*.xz out/rel/*.zip out/rel/SHA256SUMS ...)
set -euo pipefail
cd "$(dirname "$0")/.."
V=${1:?version, e.g. v0.2.4}
[ -f out/uboot/cart-ddr4.bin ] && [ -f out/uboot/cart-ddr3.bin ] || { echo "build the boot loaders first: uboot/build.sh cart-ddr4; uboot/build.sh cart-ddr3"; exit 1; }
SLOT1=1 bash tools/build.sh
rm -rf out/rel && mkdir -p out/rel
cp out/onecart.img "out/rel/onecart-$V.img"
cp out/onecart-ddr3.img "out/rel/onecart-${V}_ddr3.img"
cp out/onecart-update.zip "out/rel/onecart-$V.update.zip"
cp out/onecart-ddr3-update.zip "out/rel/onecart-${V}_ddr3.update.zip"
cd out/rel
xz -9 -T0 ./*.img
sha256sum "onecart-$V.img.xz" "onecart-$V.update.zip" "onecart-${V}_ddr3.img.xz" "onecart-${V}_ddr3.update.zip" | sed 's/ \*/  /' > SHA256SUMS
cat SHA256SUMS
