#!/bin/bash
# Build the shared software SDL runtime and the RG28XX trial userspace.
set -euo pipefail
cd "$(dirname "$0")/.."
d=out/hibernate/h700
cache=${XDG_CACHE_HOME:-$HOME/.cache}/onecart-lab
mkdir -p "$d" "$cache"
fetch() {
  if [ ! -f "$2" ]; then curl -fsSL --retry 3 "$1" -o "$2"; fi
  echo "$3  $2" | sha256sum -c -
}
cc=aarch64-linux-gnu-gcc
sdl=${SDL2_BUILD:-$cache/sdl}
if [ ! -f "$sdl/libSDL2-2.0.so.0" ]; then
  fetch https://www.libsdl.org/release/SDL2-2.32.10.tar.gz "$cache/sdl.tar.gz" 5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
  tar xzf "$cache/sdl.tar.gz" -C "$cache"
  cmake -S "$cache/SDL2-2.32.10" -B "$sdl" -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER=$cc -DCMAKE_BUILD_TYPE=Release -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL_X11=OFF \
    -DSDL_WAYLAND=OFF -DSDL_KMSDRM=OFF -DSDL_PULSEAUDIO=OFF -DSDL_ALSA=OFF -DSDL_PIPEWIRE=OFF \
    -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_IBUS=OFF -DSDL_DBUS=OFF -DSDL_LIBUDEV=OFF -DSDL_HIDAPI=OFF \
    -DSDL_JACK=OFF -DSDL_LIBSAMPLERATE=OFF
  cmake --build "$sdl" -j"$(nproc)"
fi
url=https://raw.githubusercontent.com/lz4/lz4/v1.10.0/lib
fetch "$url/lz4.c" "$cache/lz4.c" 9396f7de527bc8435de9c7569fb7998e56545a84b4f3c2d808c0235c01774539
fetch "$url/lz4.h" "$cache/lz4.h" 26b82efc53d1570f3b54eef02e9c4764c1ad374ff03cac04e2ced5ea4d4c552f
flags=(-O2 -Wall -Wextra -Werror)
$cc -Isrc -O2 -static -s tests/hibernate-boot.c src/hwwdt.c -o "$d/init"
$cc "${flags[@]}" -Isrc -I"$cache" -pthread -static -s tests/hibernate-h700.c src/hwwdt.c "$cache/lz4.c" -o "$d/run"
$cc "${flags[@]}" -DH700_PANEL -I"$sdl/include/SDL2" -I"$sdl/include-config-release/SDL2" \
  -shared -fPIC tests/hibernate-observe.c -ldl -o "$d/observe.so"
if command -v qemu-aarch64 >/dev/null; then
  $cc "${flags[@]}" -I"$sdl/include/SDL2" -I"$sdl/include-config-release/SDL2" \
    tests/hibernate-input.c -L"$sdl" -lSDL2-2.0 -ldl -o "$d/input-test"
  qemu-aarch64 -L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH="$sdl" "$d/input-test"
fi
python3 tools/mkcpio.py "$d/ramfs.cpio" "$d/init" - "$sdl/libSDL2-2.0.so.0" \
  /usr/aarch64-linux-gnu/lib/{libc.so.6,ld-linux-aarch64.so.1,libm.so.6,libdl.so.2,libpthread.so.0,libgcc_s.so.1}
