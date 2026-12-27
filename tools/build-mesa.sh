#!/usr/bin/env bash
# Builds OpenGL ES 1.1 and 2.0 for iOS 4.2.1 (armv6) on the Pi's 3D unit: Mesa's
# state tracker, shader compiler and vc4 driver as static libraries in
# build/mesa, and with them the test program build/gltest and iOS's OpenGL ES
# engine build/engine/GLEngine.
#
#   tools/build-mesa.sh [-j N]
#
# Mesa is fetched once, checked and patched (user/gles/mesa.patch) in tools/src.
# Needs tools/prefix (tools/build-toolchain.sh), clang, meson, ninja, bison,
# flex and Python's mako. To start over, remove tools/src/mesa and build/mesa.
set -euo pipefail
cd "$(dirname "$0")/.."
root="$PWD"
version=20.3.5
sum=909a72df63dfa3c0844ccf44a26ac028d148297ed333ab51560893923d7691ce
archive="tools/src/dl/mesa-$version.tar.xz"
source=tools/src/mesa
sdk=build/ios-sdk
out=build/mesa
engine=/System/Library/Frameworks/OpenGLES.framework/GLEngine.bundle/GLEngine

for tool in clang meson ninja bison flex patch pkg-config; do
    command -v "$tool" > /dev/null || { echo "$tool is missing" >&2; exit 1; }
done

if [ ! -f "$archive" ]; then
    mkdir -p tools/src/dl
    curl -fL -o "$archive.part" \
        "https://archive.mesa3d.org/older-versions/20.x/mesa-$version.tar.xz"
    mv "$archive.part" "$archive"
fi
if [ ! -f "$source/.pizxnu" ]; then
    echo "$sum  $archive" | sha256sum -c --quiet
    [ ! -e "$source" ] || { echo "$source is not from this script" >&2; exit 1; }
    mkdir -p "$source.new"
    tar xf "$archive" -C "$source.new" --strip-components=1
    patch -s -d "$source.new" -p1 < user/gles/mesa.patch
    sha256sum < user/gles/mesa.patch > "$source.new/.pizxnu"
    mv "$source.new" "$source"
elif [ "$(cat "$source/.pizxnu")" != "$(sha256sum < user/gles/mesa.patch)" ]; then
    echo "user/gles/mesa.patch has changed: remove $source and $out" >&2
    exit 1
fi

tools/ios-sdk
mkdir -p "$sdk/pkgconfig"
package() { # name version: a stand-in, whose headers are in user/gles/drm
    printf 'Name: %s\nDescription: stand-in\nVersion: %s\nCflags: -I%s\nLibs:\n' \
        "$1" "$2" "$root/user/gles/drm" > "$sdk/pkgconfig/$1.pc"
}
package libdrm 2.4.104
package expat 2.4.0
package zlib 1.2.11
cat > "$sdk/cross.ini" <<END
[binaries]
c = '$root/$sdk/cc'
cpp = '$root/$sdk/c++'
ar = '$root/tools/prefix/bin/arm-apple-darwin10-ar'
strip = '$root/tools/prefix/bin/arm-apple-darwin10-strip'
ranlib = '$root/$sdk/ranlib'
pkg-config = 'pkg-config'
[properties]
needs_exe_wrapper = true
pkg_config_libdir = '$root/$sdk/pkgconfig'
[host_machine]
system = 'darwin'
cpu_family = 'arm'
cpu = 'armv6'
endian = 'little'
END

if [ ! -f "$out/build.ninja" ]; then
    options="-Dplatforms= -Dgallium-drivers=vc4 -Dvulkan-drivers= -Ddri-drivers="
    for off in dri3 glx egl gbm llvm shader-cache zstd valgrind libunwind \
        gallium-xa gallium-va gallium-vdpau gallium-xvmc gallium-omx; do
        options="$options -D$off=disabled"
    done
    # shellcheck disable=SC2086
    meson setup "$out" "$source" --cross-file "$sdk/cross.ini" $options \
        -Dgles1=enabled -Dgles2=enabled -Dopengl=true -Dshared-glapi=enabled \
        -Dbuild-tests=false --buildtype=release -Db_ndebug=true \
        > build/mesa.conf 2>&1 || { tail -20 build/mesa.conf >&2; exit 1; }
fi

# The dispatcher's objects are enough: its library is for other systems.
glapi="$(ninja -C "$out" -t targets all |
    grep -oE '^src/mapi/shared-glapi/libglapi\.0\.dylib\.p/[^:]*\.o')"
libraries="util/libmesa_util.a util/format/libmesa_format.a
    mapi/glapi/libglapi_static.a compiler/libcompiler.a compiler/nir/libnir.a
    compiler/glsl/glcpp/libglcpp.a compiler/glsl/libglsl.a
    broadcom/cle/libbroadcom_cle.a broadcom/liblibbroadcom_v3d.a
    mesa/libmesa_common.a mesa/libmesa_gallium.a
    gallium/auxiliary/libgallium.a gallium/drivers/vc4/libvc4.a"
targets="$glapi"
for library in $libraries; do targets="$targets src/$library"; done
# shellcheck disable=SC2086
ninja -C "$out" "$@" $targets > build/mesa.out 2>&1 ||
    { grep -E 'error' build/mesa.out | head -20 >&2; exit 1; }

cc="$sdk/cc"
flags="-O2 -std=gnu99 -Wall -Iuser/gles -Iuser/gles/drm -I$source/include"
# pzgl.c sees Mesa's inner structures, so it needs the same definitions.
defines="$(python3 - "$out/compile_commands.json" <<'END'
import json
import shlex
import sys
for command in json.load(open(sys.argv[1])):
    if command["file"].endswith("vc4_screen.c"):
        print(" ".join(a for a in shlex.split(command["command"])
                       if a.startswith("-D")))
        break
END
)"
# shellcheck disable=SC2086
{
    mesa="$flags $defines -I$source/src -I$source/src/mesa
        -I$source/src/mapi -I$source/src/gallium/include
        -I$source/src/gallium/auxiliary -I$source/src/gallium/drivers
        -I$out/src -I$out/src/mapi/glapi/gen"
    mkdir -p build/engine
    tools/make-gl-table.py user/gles/engine/functions.txt \
        "$source/src/mapi/glapi/registry/gl.xml" > build/engine/table.inc
    $cc $flags -Wextra -Ixnu/iokit/Drivers/graphics/drvBCM2835V3D \
        -c user/gles/v3d_drm.c -o build/v3d_drm.o &
    $cc $mesa -c user/gles/pzgl.c -o build/pzgl.o &
    $cc $flags -c user/gles/gltest.c -o build/gltest.o &
    $cc $flags -c user/gles/eagltest.c -o build/eagltest.o &
    $cc $mesa -fvisibility=hidden -Ibuild/engine \
        -c user/gles/engine/engine.c -o build/engine/engine.o &
    $cc $flags -Wextra -fvisibility=hidden -c user/gles/engine/pvrtc.c \
        -o build/engine/pvrtc.o &
    for job in $(jobs -p); do wait "$job"; done
    link() { (cd "$out" && "$root/$sdk/c++" "$@" $targets -L"$root/$sdk" \
        -lIOKit -Wl,-dead_strip); }
    link "$root"/build/{gltest,pzgl,v3d_drm}.o -o "$root/build/gltest" &
    printf '_gli%s\n' '*' > build/engine/exports
    link -dynamiclib -install_name "$engine" "$root"/build/engine/{engine,pvrtc}.o \
        "$root"/build/{pzgl,v3d_drm}.o -lIOSurface -lGFXShared \
        -Wl,-exported_symbols_list,"$root/build/engine/exports" \
        -o "$root/build/engine/GLEngine" &
    $cc $flags -fvisibility=hidden user/gles/engine/renderer.c -dynamiclib \
        -install_name "${engine%/GLE*/*}/GLRendererFloatPi.bundle/GLRendererFloatPi" \
        -o build/engine/GLRendererFloatPi &
    $sdk/cc $flags user/gles/cube/main.c -L$sdk -lOpenGLES -lUIKit \
        -lCoreFoundation -lFoundation -lobjc -o build/cube &
    $sdk/cc $flags user/gles/installer/main.c -L$sdk -lUIKit \
        -lCoreFoundation -lFoundation -lobjc -o build/installer &
    $sdk/c++ build/eagltest.o -L$sdk -lOpenGLES -lIOSurface -lCoreFoundation \
        -lFoundation -lobjc -o build/eagltest &
    for job in $(jobs -p); do wait "$job"; done
}
for made in build/gltest build/eagltest build/{cube,installer} build/engine/{GLEngine,GLRendererFloatPi}; do
    cp "$made" "$made.full"
    tools/prefix/bin/arm-apple-darwin10-strip -S -x "$made"
    echo "Wrote $made: $(stat -c %s "$made") bytes"
done
