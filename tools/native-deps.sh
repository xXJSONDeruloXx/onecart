#!/bin/bash
# Inside a disposable Debian trixie builder. Keep /build and /kbuild separate
# from the stock OneCart volumes, and never put the disc inside this container.
set -euo pipefail
cd /build
export DEBIAN_FRONTEND=noninteractive
dpkg --add-architecture arm64
echo "deb http://deb.debian.org/debian trixie-backports main" >/etc/apt/sources.list.d/bp.list
apt-get update -qq
apt-get install -y --no-install-recommends gcc libc6-dev gcc-aarch64-linux-gnu g++-aarch64-linux-gnu \
  make cmake git python3 ca-certificates curl bc bison flex libssl-dev libelf-dev rsync xz-utils cpio glslang-tools \
  kmod patch device-tree-compiler lz4 ccache zlib1g-dev:arm64 libvulkan-dev:arm64 pkg-config \
  libdrm-dev:arm64 libgbm-dev:arm64 libudev-dev:arm64 libasound2-dev:arm64 libegl-dev:arm64 libgles-dev:arm64
apt-get install -y --no-install-recommends -t trixie-backports mesa-vulkan-drivers:arm64
if [ ! -f sdl.tar.gz ]; then
  curl -fsSL https://www.libsdl.org/release/SDL3-3.4.2.tar.gz -o sdl.tar.gz
fi
echo 'ef39a2e3f9a8a78296c40da701967dd1b0d0d6e267e483863ce70f8a03b4050c  sdl.tar.gz' | sha256sum -c -
tar xf sdl.tar.gz
patch -d SDL3-3.4.2 -p1 < /w/tests/sdl-panvk.patch
patch -d SDL3-3.4.2 -p1 < /w/tests/sdl-pages.patch
export PKG_CONFIG_LIBDIR=/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig
cmake -S SDL3-3.4.2 -B sdl -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
  -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/build/sdk \
  -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_KMSDRM=ON -DSDL_UNIX_CONSOLE_BUILD=ON -DSDL_PIPEWIRE=OFF \
  -DSDL_PULSEAUDIO=OFF -DSDL_SNDIO=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_LIBUDEV=OFF
cmake --build sdl -j"$(nproc)"
cmake --install sdl
