#!/bin/bash
set -euo pipefail
cd /build/game
patch -p1 < /w/tests/native-mobile.patch
for name in car mesh; do
    glslangValidator -V -Os --vn "handheld_$name" -o "src/b3gfx/handheld_$name.h" "src/b3gfx/shaders/$name.frag"
done
