#!/bin/bash
# Builds and runs tests/unit.c (card writes, finding the game, settings.ini) with the address and undefined-behaviour sanitizers: directly
# on Linux with a C compiler, otherwise in the pinned build image.
#   tools/unit-test.sh
set -euo pipefail
cd "$(dirname "$0")/.."
if [ "$(uname -s)" = Linux ] && command -v cc >/dev/null; then
  out=$(mktemp)
  trap 'rm -f "$out"' EXIT
  cc -std=gnu11 -O1 -g -Wall -Wextra -Wno-format-truncation -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -o "$out" tests/unit.c src/settings.c src/storage.c src/pergame.c src/guide.c
  "$out"
else
  path() { cygpath -w "$1" 2>/dev/null || echo "$1"; }
  MSYS_NO_PATHCONV=1 docker run --rm -e DEBIAN_FRONTEND=noninteractive -v "$(path "$PWD"):/w" -w /w \
    debian:trixie@sha256:3cda3ca472ce45507a5109c6a3907093e24d9ae67d55954c9a07a45665dafba2 bash -c 'apt-get update -qq && apt-get install -y -qq gcc libc6-dev >/dev/null && bash tools/unit-test.sh'
fi
