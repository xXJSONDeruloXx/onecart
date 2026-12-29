#!/bin/bash
# Build a local checkout of the existing PS2 port. No disc files needed to compile.
set -euo pipefail
cd /build
rev=7c988a9d326ac3727285eebdbdfe4b19821c68a1
test "$(git -c safe.directory=/port -C /port rev-parse HEAD)" = "$rev"
mkdir -p game
git -c safe.directory=/port -c core.autocrlf=false -C /port archive "$rev" | tar xf - -C game
cd game
patch -p1 < /w/tests/native-history.patch
patch -p1 < /w/tests/native-light.patch
patch -p1 < /w/tests/native-filter.patch
patch -p1 < /w/tests/native-distance.patch
bash /w/tools/native-shaders.sh
cp /w/tests/native-cars.h src/b3replay/handheld_cars.h
patch -p1 < /w/tests/native-cars.patch
patch -p1 < /w/tests/native-lod.patch
patch -p1 < /w/tests/native-range.patch
patch -p1 < /w/tests/native-linear.patch
patch -p1 < /w/tests/native-pace.patch
args=(-j"${JOBS:-8}" CXX=aarch64-linux-gnu-g++ CC=aarch64-linux-gnu-gcc
      CXXFLAGS="-O2 -mcpu=cortex-a53 -g0" SDL3_CFLAGS=-I/build/sdk/include
      SDL3_LIBS="-L/build/sdk/lib -lSDL3 -Wl,-rpath-link,/usr/lib/aarch64-linux-gnu")
make "${args[@]}" BUILD=gfx gfx/libb3render.so
make "${args[@]}" build/native_play
