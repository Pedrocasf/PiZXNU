#!/usr/bin/env bash
# Test, on this computer, how the OpenGL ES engine unpacks PVRTC textures
# (user/gles/pvrtctest.c), with the compiler's checks for memory errors.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$root/build"
clang -std=gnu99 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -I"$root/user/gles" \
    -o "$root/build/pvrtctest" "$root/user/gles/pvrtctest.c" \
    "$root/user/gles/engine/pvrtc.c"
"$root/build/pvrtctest"
