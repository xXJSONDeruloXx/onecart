#!/bin/bash
# OneCart's kernel: kernel.org 7.2 with ROCKNIX's H700 patches and configuration (the same base as MicroDeck), changed for a single-game boot:
#  - OneCart's initramfs (init + frontend) built in: no initrd for the bootloader to load
#  - the pad driver (rocknix-singleadc-joypad) built in instead of a module
#  - the sunxi watchdog driver left out: it stops the watchdog U-Boot starts; OneCart feeds the watchdog itself (src/hwwdt.h)
#  - a USB serial console (g_serial, ttyGS0): the kernel's messages reach the PC while developing
#  - no framebuffer console or logo: the panel shows nothing until the game
# Runs inside the container started by tools/build.sh; the tree is kept in the onecart-kernel volume, so a changed initramfs only relinks.
#   kernel/build.sh <initramfs.cpio>     -> /w/out/kernel/{Image,rg28xx.dtb}
set -euo pipefail
CPIO=${1:?initramfs cpio}
KVER=7.2
KSHA256=f9fef3d14c0df53819026f4be74459835c2a0b0dcbf5b5bbd9ea19f0829402b3
ROCKNIX_COMMIT=cefc14339a4ae18c02bb69888f27835e50664b60
JOYPAD_COMMIT=005033d1ddd8746c771f2c81f1174f2d892541c9
JOYPAD_SHA256=7a9a90d9d25d48384771bf8fe7cfb53bba708b64aa4e56d44e71205a8bcc699a
K=/kbuild
RK=$K/rocknix/projects/ROCKNIX
# every H700 handheld's panel description, from ROCKNIX's sources at the commit above
PANELS=/projects/ROCKNIX/packages/linux-firmware/kernel-firmware/extra-firmware/panels
# The compiler's results are cached by their inputs' content (ccache): a fresh tree, as CI unpacks each time, then compiles in about a
# minute, and a changed source still compiles anew. The cache lives in the kept volume, or where tools/build.sh mounts it (CI saves it).
export CCACHE_DIR=${CCACHE_DIR:-$K/ccache} CCACHE_MAXSIZE=2G CCACHE_COMPILERCHECK=content
M=(ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- CC="ccache aarch64-linux-gnu-gcc")
step() { echo "== $(date +%H:%M:%S) $*"; }
mkdir -p $K /w/out/kernel

if [ ! -f $K/linux/.onecart-configured ]; then
  step "kernel source $KVER"
  [ -f $K/linux-$KVER.tar.xz ] || curl -fsSL -o $K/linux-$KVER.tar.xz https://www.kernel.org/pub/linux/kernel/v7.x/linux-$KVER.tar.xz
  echo "$KSHA256  $K/linux-$KVER.tar.xz" | sha256sum -c -
  rm -rf $K/linux && mkdir $K/linux && tar -xf $K/linux-$KVER.tar.xz -C $K/linux --strip-components=1

  step "ROCKNIX patches"
  [ -d $K/rocknix/.git ] || git clone -q --filter=blob:none --no-checkout https://github.com/ROCKNIX/distribution $K/rocknix
  git -C $K/rocknix sparse-checkout set --no-cone /projects/ROCKNIX/packages/linux/patches /projects/ROCKNIX/devices/H700/patches/linux \
    /projects/ROCKNIX/devices/H700/linux $PANELS
  git -C $K/rocknix checkout -q $ROCKNIX_COMMIT
  for dir in $RK/packages/linux/patches/mainline $RK/packages/linux/patches/default $RK/packages/linux/patches/$KVER $RK/devices/H700/patches/linux; do
    [ -d "$dir" ] || continue
    for p in $(ls "$dir"/*.patch 2>/dev/null | sort); do
      if grep -qE '^GIT binary patch$|^rename from|^rename to' "$p"; then
        sed -e 's#@TARGET_CPU@#cortex-a53#g' -e 's#@DEVICE@#H700#g' "$p" | git -C $K/linux apply -p1
      else
        sed -e 's#@TARGET_CPU@#cortex-a53#g' -e 's#@DEVICE@#H700#g' "$p" | patch -d $K/linux -p1 --no-backup-if-mismatch -s
      fi
    done
  done
  rsync -a $RK/devices/H700/linux/dts/ $K/linux/arch/arm64/boot/dts/

  step "pad driver, built in"
  curl -fsSL -o $K/joypad.tar.gz https://github.com/hackbar/rocknix-joypad/archive/$JOYPAD_COMMIT.tar.gz
  echo "$JOYPAD_SHA256  $K/joypad.tar.gz" | sha256sum -c -
  rm -rf $K/joypad && mkdir $K/joypad && tar -xzf $K/joypad.tar.gz -C $K/joypad --strip-components=1
  patch -d $K/joypad -p1 -s < /w/kernel/joypad-rumble-no-mutex.patch
  cp $K/joypad/rocknix-singleadc-joypad.c $K/joypad/rocknix-joypad.h $K/linux/drivers/input/joystick/
  echo 'obj-y += rocknix-singleadc-joypad.o' >> $K/linux/drivers/input/joystick/Makefile

  touch $K/linux/.onecart-configured
fi

# OneCart's own kernel changes, each applied once to the kept tree
for p in /w/kernel/fbdev-absolute-pan.patch; do
  mark=$K/linux/.onecart-$(basename $p .patch)
  [ -f $mark ] || { step "patch $(basename $p)"; patch -d $K/linux -p1 -s --no-backup-if-mismatch < $p; touch $mark; }
done

# bump when the options below change
CONFIG_REV=9
if [ "${NATIVE_TRIAL:-0}" = 1 ]; then CONFIG_REV=9-native4; fi
if [ "$(cat $K/linux/.onecart-config-rev 2>/dev/null)" != $CONFIG_REV ]; then
  step "configuration"
  cd $K/linux
  cp $RK/devices/H700/linux/linux.aarch64.conf .config
  scripts/config --set-str CONFIG_INITRAMFS_SOURCE /w/out/initramfs.cpio
  # every H700 handheld's panel: the device tree picks one by name
  git -C $K/rocknix sparse-checkout add $PANELS
  rm -rf external-firmware && mkdir -p external-firmware/panels && cp -L $K/rocknix$PANELS/*.panel external-firmware/panels/
  scripts/config --set-str CONFIG_EXTRA_FIRMWARE "$(cd external-firmware && ls panels/*.panel | xargs)"
  scripts/config --set-str CONFIG_EXTRA_FIRMWARE_DIR external-firmware
  scripts/config --set-str CONFIG_DEFAULT_HOSTNAME onecart
  scripts/config --set-str CONFIG_LOCALVERSION "-onecart"
  scripts/config -d CONFIG_SUNXI_WATCHDOG
  scripts/config -e CONFIG_USB_G_SERIAL -e CONFIG_U_SERIAL_CONSOLE
  # nothing but the game ever reaches the panel: no text console, no logo
  scripts/config -d CONFIG_FRAMEBUFFER_CONSOLE -d CONFIG_LOGO
  # trial kernels are booted from the running system (kexec) before they replace the one on the card: a bad one only costs a reset
  scripts/config -e CONFIG_KEXEC_FILE -e CONFIG_KEXEC
  # a smaller Image loads faster from the card: no network, GPU, USB host, other filesystems, modules or virtualization
  for opt in NET DRM_PANFROST DRM_LIMA MEDIA_SUPPORT SND_USB_AUDIO USB_EHCI_HCD USB_OHCI_HCD USB_STORAGE USB_HID BTRFS_FS EXT4_FS SQUASHFS \
    F2FS_FS FUSE_FS OVERLAY_FS NFS_FS BPF_SYSCALL KVM VIRTUALIZATION MODULES KALLSYMS_ALL PROFILING PCI SCSI ATA SWAP ZRAM CGROUPS NAMESPACES \
    SECURITY AUDIT SUN4I_EMAC WATCHDOG SERIAL_8250 NTFS3_FS BLK_DEV_LOOP CRYPTO_JITTERENTROPY NUMA HUGETLBFS BLK_DEV_DM MD LEDS_TRIGGER_CPU PPS \
    USB_ACM USB_WDM I2C_CHARDEV CRYPTO_DEV_SUN8I_CE SYSTEM_TRUSTED_KEYRING ASYMMETRIC_KEY_TYPE IOSCHED_BFQ MQ_IOSCHED_KYBER QUOTA SERIAL_DEV_BUS \
    ARM_SCMI_PROTOCOL DEBUG_FS KEY_DH_OPERATIONS TCG_TPM CRYPTO_DH CRYPTO_ECDH CRYPTO_ECC CRYPTO_DRBG CRYPTO_JITTERENTROPY \
    SLUB_DEBUG LEGACY_PTYS DRM_PANEL_SIMPLE; do
    scripts/config -d CONFIG_$opt
  done
  if [ "${NATIVE_TRIAL:-0}" = 1 ]; then
    scripts/config -e DRM_PANFROST -e EXT4_FS -e SWAP -e ZRAM -e ZRAM_BACKEND_LZ4 -e ZRAM_DEF_COMP_LZ4
    scripts/config --set-str CONFIG_INITRAMFS_SOURCE /build/trial.cpio
  fi
  make "${M[@]}" olddefconfig </dev/null >/dev/null
  if [ "${NATIVE_TRIAL:-0}" = 1 ]; then
    for opt in DRM_PANFROST EXT4_FS SWAP ZRAM; do grep -qx "CONFIG_$opt=y" .config || exit 1; done
  fi
  for opt in KEXEC_FILE USB_G_SERIAL U_SERIAL_CONSOLE DRM_SUN4I DRM_PANEL_MIPI SND_SUN4I_CODEC MMC_SUNXI VFAT_FS MFD_AXP20X_I2C INPUT_AXP20X_PEK KEYBOARD_GPIO IIO BLK_DEV_INITRD DEVMEM; do grep -E "^CONFIG_$opt=y" .config || { echo "CONFIG_$opt did not stick"; grep -E "CONFIG_$opt" .config; exit 1; }; done
  for opt in SUNXI_WATCHDOG FRAMEBUFFER_CONSOLE CRYPTO_JITTERENTROPY; do grep -q "^CONFIG_$opt=y" .config && { echo "CONFIG_$opt is still in"; exit 1; }; done
  echo $CONFIG_REV > .onecart-config-rev
fi

cd $K/linux
if [ "${NATIVE_TRIAL:-0}" = 1 ]; then
  if [ "$CPIO" != /build/trial.cpio ]; then cp "$CPIO" /build/trial.cpio; fi
else
  [ -f "$CPIO" ] && [ "$CPIO" != /w/out/initramfs.cpio ] && cp "$CPIO" /w/out/initramfs.cpio
fi
step "build"
DTBS=$(cd arch/arm64/boot/dts && ls allwinner/sun50i-h700-anbernic-*.dts | sed 's/\.dts$/.dtb/')
DTC_FLAGS=-@ make "${M[@]}" -j"$(nproc)" Image $DTBS >/tmp/kbuild.log 2>&1 || { tail -40 /tmp/kbuild.log; exit 1; }
cp arch/arm64/boot/Image /w/out/kernel/Image
# one device tree per handheld, named by model (rg35xx-plus, rg40xx-h-v2-panel, ...), for DDR4 and DDR3 boards alike
rm -rf /w/out/kernel/dtb && mkdir -p /w/out/kernel/dtb
for f in $DTBS; do
  model=$(basename $f .dtb | sed 's/^sun50i-h700-anbernic-//')
  d=/w/out/kernel/dtb/$model.dtb
  cp arch/arm64/boot/dts/$f $d
  # the Wi-Fi slot is never used and its probe holds up init by ~150 ms
  fdtput -t s $d /soc/mmc@4021000 status disabled
  # The memory supply (DCDC3) is set by the boot loader, which differs by memory type: 1.1 V for DDR4, 1.2 V for DDR3. A range covering
  # both keeps Linux from changing it (it sets a regulator only when min equals max, or when it is outside the range), so one device
  # tree, and one update, fits both.
  dcdc3=$(fdtget -t s $d /__symbols__ reg_dcdc3)
  fdtput -t u $d $dcdc3 regulator-min-microvolt 1100000
  fdtput -t u $d $dcdc3 regulator-max-microvolt 1200000
done
cp /w/out/kernel/dtb/rg28xx.dtb /w/out/kernel/rg28xx.dtb
cp .config /w/out/kernel/config
ls -l /w/out/kernel/
