#!/usr/bin/env bash
# Test, on this computer, the kernel's checks of jobs for the 3D unit
# (user/v3dcheck.c), with the compiler's checks for memory errors.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
v3d="$root/xnu/iokit/Drivers/graphics/drvBCM2835V3D"
mkdir -p "$root/build"
clang -std=gnu99 -O1 -g -Wall -Wno-format -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -fno-sanitize=alignment \
    -I"$v3d" -I"$root/user" -o "$root/build/v3dcheck" "$root/user/v3dcheck.c" \
    "$v3d/vc4_validate.c" "$v3d/vc4_validate_shaders.c" "$v3d/vc4_render_cl.c"
"$root/build/v3dcheck" "$@"
