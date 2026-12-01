#!/bin/bash
# Builds TF-A bl31 and U-Boot for the RG28XX in Docker (inputs from the MicroDeck project: DRAM patch, RAM defconfig).
#   uboot/build.sh fel      loaded over FEL from muOS: boots OneCart from slot 2 with the watchdog running; any failure resets to muOS
#   uboot/build.sh cart     the cartridge for the RG28XX alone (its own DRAM values): written at 8 KiB on the card, boots OneCart from slot 1
#   uboot/build.sh cart-ddr4, cart-ddr3   the cartridge for every H700 handheld (ROCKNIX's set-ups, uboot/h700), one per memory type
# Output: out/uboot/<variant>.bin
set -euo pipefail
cd "$(dirname "$0")/.."
variant=${1:?variant: fel}
cfg=rg28xx_lpddr4_defconfig; dir=uboot; cfgfile=$variant.config
case $variant in
  cart-ddr4) cfg=anbernic_rg35xx_h700_lpddr4_defconfig; dir=uboot/h700; cfgfile=cart.config ;;
  cart-ddr3) cfg=anbernic_rg35xx_h700_lpddr3_defconfig; dir=uboot/h700; cfgfile=cart.config ;;
esac
[ -f "uboot/$cfgfile" ] || { echo "no uboot/$cfgfile"; exit 1; }
exec env MSYS_NO_PATHCONV=1 docker run --rm --platform linux/amd64 -v "$(cygpath -w "$PWD" 2>/dev/null || pwd):/w" -v onecart-uboot:/src -w /w debian:trixie@sha256:3cda3ca472ce45507a5109c6a3907093e24d9ae67d55954c9a07a45665dafba2 bash -c "
set -e; export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null
apt-get install -y -qq git make gcc gcc-aarch64-linux-gnu bison flex bc python3 python3-pyelftools python3-setuptools python3-dev \
  swig libssl-dev libgnutls28-dev uuid-dev device-tree-compiler curl xxd >/dev/null 2>&1
cd /src
[ -d tfa ] || git clone -q --depth 1 -b lts-v2.12.1 https://github.com/TrustedFirmware-A/trusted-firmware-a tfa
[ -f tfa/build/sun50i_h616/release/bl31.bin ] || make -s -C tfa CROSS_COMPILE=aarch64-linux-gnu- PLAT=sun50i_h616 DEBUG=0 bl31 >/dev/null
rm -rf u-boot-2026.01 && curl -fsSL https://github.com/u-boot/u-boot/archive/v2026.01.tar.gz | tar xz && cd u-boot-2026.01
for p in /w/$dir/0*.patch; do patch -p1 -s < \$p; done
[ $dir = uboot ] && cat /w/uboot/rg40xx-h-mmc2.dtsi >> dts/upstream/src/arm64/allwinner/sun50i-h700-anbernic-rg35xx-2024.dts
cp /w/$dir/$cfg configs/
make -s CROSS_COMPILE=aarch64-linux-gnu- $cfg
[ $variant = fel ] && cat /w/uboot/fel-debug.config >> .config
[ $variant = felcart ] && cat /w/uboot/cart.config >> .config
cat /w/uboot/$cfgfile >> .config
make -s CROSS_COMPILE=aarch64-linux-gnu- olddefconfig
grep -E 'SLOT_EXTRA|BOOTCOMMAND=|BOOTDELAY|^CONFIG_WDT|WATCHDOG_AUTOSTART|CMD_POWEROFF|SYSRESET' .config
make -s -j\$(nproc) CROSS_COMPILE=aarch64-linux-gnu- BL31=/src/tfa/build/sun50i_h616/release/bl31.bin SCP=/dev/null
mkdir -p /w/out/uboot && cp u-boot-sunxi-with-spl.bin /w/out/uboot/$variant.bin
ls -la /w/out/uboot/$variant.bin
"
