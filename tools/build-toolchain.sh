#!/usr/bin/env bash
# Builds the host tools PiZXNU needs, all into tools/prefix (nothing system-wide):
#   cctools + ld64 (cctools-port)   Mach-O as/ld/lipo/otool/nm/strip for arm-apple-darwin10
#   MIG (bootstrap_cmds)            Mach Interface Generator
#   qemu-system-arm                 raspi0 machine for boot testing
# Usage: tools/build-toolchain.sh [cctools|mig|qemu|all]   (default: all)
set -euo pipefail

TOOLS="$(cd "$(dirname "$0")" && pwd)"
SRC="$TOOLS/src"
PREFIX="$TOOLS/prefix"
TARGET=arm-apple-darwin10
JOBS="${JOBS:-$(nproc)}"

CCTOOLS_REPO=https://github.com/tpoechtrager/cctools-port.git
CCTOOLS_REF="${CCTOOLS_REF:-1010.6-ld64-951.9}"
MIG_REPO=https://github.com/apple-oss-distributions/bootstrap_cmds.git
MIG_REF="${MIG_REF:-bootstrap_cmds-136}"
DISPATCH_REPO=https://github.com/swiftlang/swift-corelibs-libdispatch.git
DISPATCH_REF="${DISPATCH_REF:-swift-6.0.3-RELEASE}"
QEMU_URL="${QEMU_URL:-https://download.qemu.org/qemu-9.2.4.tar.xz}"

mkdir -p "$SRC" "$PREFIX/bin"

fetch_git() { # repo ref dir
  [ -d "$3/.git" ] || git clone -q --depth 1 --branch "$2" "$1" "$3"
}

# ld64 needs Blocks and libdispatch, which Debian does not ship by default.
build_dispatch() {
  [ -f "$PREFIX/lib/libdispatch.so" ] && return
  fetch_git "$DISPATCH_REPO" "$DISPATCH_REF" "$SRC/libdispatch"
  # Its -Werror trips on warnings newer than this release of libdispatch.
  sed -i '/:-Werror>/d' "$SRC/libdispatch/cmake/modules/DispatchCompilerWarnings.cmake"
  cmake -S "$SRC/libdispatch" -B "$SRC/libdispatch/build" -G Ninja \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DBUILD_TESTING=OFF >/dev/null
  ninja -C "$SRC/libdispatch/build" install > "$SRC/libdispatch.log" 2>&1 \
    || { tail -30 "$SRC/libdispatch.log"; exit 1; }
}

build_cctools() {
  build_dispatch
  fetch_git "$CCTOOLS_REPO" "$CCTOOLS_REF" "$SRC/cctools-port"
  cd "$SRC/cctools-port/cctools"
  [ -f Makefile ] || CC=clang CXX=clang++ ./configure --prefix="$PREFIX" --target="$TARGET" \
      --with-libdispatch="$PREFIX" --with-libblocksruntime="$PREFIX" \
      LDFLAGS="-Wl,-rpath,$PREFIX/lib" >/dev/null
  { make -j"$JOBS" && make install; } > "$SRC/cctools.log" 2>&1 \
    || { grep -E "error|Error" "$SRC/cctools.log" | head -30; exit 1; }
  # Host copies of the Mach-O headers, used by xnu/SETUP tools (kextsymboltool, setsegname).
  mkdir -p "$PREFIX/include"
  cp -a include/mach-o include/mach "$PREFIX/include/" 2>/dev/null || true
  # clang driver wrappers for the Darwin target, used by MIG and the XNU build.
  for t in clang clang++; do
    printf '#!/bin/sh\nexec %s -target %s "$@"\n' "$t" "$TARGET" > "$PREFIX/bin/$TARGET-$t"
    chmod 755 "$PREFIX/bin/$TARGET-$t"
  done
  echo "cctools: $("$PREFIX/bin/$TARGET-ld" -v 2>&1 | head -1)"
}

build_mig() {
  fetch_git "$MIG_REPO" "$MIG_REF" "$SRC/bootstrap_cmds"
  local m="$SRC/bootstrap_cmds/migcom.tproj" out="$SRC/mig-build" xnu="$TOOLS/../xnu"
  # migcom needs <mach/*.h> from the host. Use xnu's own, plus the small shims in
  # tools/host-include for the Darwin-only typedefs they pull in.
  local inc="$out/include"
  mkdir -p "$inc"
  ln -sfn "$xnu/osfmk/mach" "$inc/mach"
  ln -sfn "$xnu/libkern/libkern" "$inc/libkern"
  ( cd "$out"
    bison -y -d -o parser.c "$m/parser.y" && cp parser.h y.tab.h
    flex -o lexxer.c "$m/lexxer.l"
    cc -O2 -w -include sys/types.h -include stdint.h -I"$m" -I. -I"$inc" \
       -I"$TOOLS/host-include" -D__private_extern__= -D__LITTLE_ENDIAN__=1 -DMIG_VERSION='"bootstrap_cmds-pizxnu"' \
       $(ls "$m"/*.c | grep -v /handler.c) parser.c lexxer.c -o migcom )
  mkdir -p "$PREFIX/libexec"
  install -m755 "$out/migcom" "$PREFIX/libexec/migcom"
  # mig preprocesses .defs with the target C compiler; default it to ours, not xcrun.
  sed -e "s#^if \[ -z \"\${MIGCC}\" \]; then#: \${MIGCC:=$PREFIX/bin/$TARGET-clang}\n&#" \
      "$m/mig.sh" > "$PREFIX/bin/mig"
  chmod 755 "$PREFIX/bin/mig"
  echo "mig: $PREFIX/bin/mig"
}

build_qemu() {
  local tb="$SRC/$(basename "$QEMU_URL")" dir="$SRC/qemu"
  [ -f "$tb" ] || curl -fsSL "$QEMU_URL" -o "$tb"
  [ -d "$dir" ] || { mkdir -p "$dir"; tar -xJf "$tb" -C "$dir" --strip-components=1; }
  cd "$dir"
  [ -d build ] || ./configure --prefix="$PREFIX" --target-list=arm-softmmu \
      --disable-docs --disable-werror --disable-gtk --disable-sdl --disable-opengl >/dev/null
  { make -j"$JOBS" && make install; } > "$SRC/qemu.log" 2>&1 \
    || { grep -E "error" "$SRC/qemu.log" | head -30; exit 1; }
  "$PREFIX/bin/qemu-system-arm" --version | head -1
}

case "${1:-all}" in
  cctools) build_cctools ;;
  mig) build_mig ;;
  qemu) build_qemu ;;
  all) build_cctools; build_mig; build_qemu ;;
  *) echo "usage: $0 [cctools|mig|qemu|all]" >&2; exit 2 ;;
esac
