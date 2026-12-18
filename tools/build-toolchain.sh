#!/usr/bin/env bash
# Builds the host tools PiZXNU needs, all into tools/prefix (nothing system-wide):
#   cctools + ld64 (cctools-port)   Mach-O as/ld/lipo/otool/nm/strip for arm-apple-darwin10
#   MIG (bootstrap_cmds)            Mach Interface Generator
#   xnu host tools                  config, kextsymboltool, setsegname (tools/xnu-setup,
#                                   from xnu-1699 SETUP), unifdef, tcsh (for doconf)
#   qemu-system-arm                 raspi0 machine for boot testing
# relpath and decomment are small scripts kept in tools/host-bin.
# Usage: tools/build-toolchain.sh [cctools|mig|xnutools|qemu|all]   (default: all)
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
UNIFDEF_REPO=https://github.com/fanf2/unifdef.git
UNIFDEF_REF="${UNIFDEF_REF:-unifdef-2.9}"
TCSH_REPO=https://github.com/tcsh-org/tcsh.git
TCSH_REF="${TCSH_REF:-TCSH6_24_16}"
QEMU_URL="${QEMU_URL:-https://download.qemu.org/qemu-9.2.4.tar.xz}"

mkdir -p "$SRC" "$PREFIX/bin"

fetch_git() { # repo ref dir
  [ -d "$3/.git" ] || git -c advice.detachedHead=false clone -q --depth 1 --branch "$2" "$1" "$3"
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

build_xnutools() {
  local cct="$SRC/cctools-port/cctools" out="$SRC/xnutools" x="$TOOLS/xnu-setup"
  [ -f "$cct/libstuff/.libs/libstuff.a" ] || build_cctools
  mkdir -p "$out"
  local hostflags=(-w -O1 -include "$TOOLS/host-include/linux-compat.h" -I"$TOOLS/host-include")
  local machoflags=(-fblocks -D__LITTLE_ENDIAN__=1 -DHAVE_BCOPY=1 -DHAVE_BCMP=1 -DHAVE_BZERO=1
                    -DHAVE_INDEX=1 -DHAVE_RINDEX=1 -I"$cct/include" -I"$cct/include/foreign")
  local machlibs=("$cct/libmacho/.libs/libmacho.a" "$cct/libstuff/.libs/libstuff.a" -luuid -lstdc++)
  ( cd "$out"
    bison -y -d -o parser.c "$x/config/parser.y"
    flex --header-file=lexer.yy.h -o lexer.yy.c "$x/config/lexer.l"
    clang "${hostflags[@]}" -I"$x/config" -I. "$x"/config/*.c parser.c lexer.yy.c -o config
    for t in kextsymboltool setsegname; do
      clang "${hostflags[@]}" "${machoflags[@]}" "$x/$t/$t.c" -o "$t" "${machlibs[@]}"
    done )
  install -m755 "$out/config" "$out/kextsymboltool" "$out/setsegname" "$PREFIX/bin/"
  install -m755 "$x/config/doconf" "$PREFIX/bin/doconf"

  fetch_git "$UNIFDEF_REPO" "$UNIFDEF_REF" "$SRC/unifdef"
  make -C "$SRC/unifdef" unifdef >/dev/null
  install -m755 "$SRC/unifdef/unifdef" "$PREFIX/bin/unifdef"

  if [ ! -x "$PREFIX/bin/tcsh" ]; then
    fetch_git "$TCSH_REPO" "$TCSH_REF" "$SRC/tcsh"
    ( cd "$SRC/tcsh" && ./configure --prefix="$PREFIX" >/dev/null && make -j"$JOBS" >/dev/null \
      && make install >/dev/null )
  fi
  ln -sfn tcsh "$PREFIX/bin/csh"
  echo "xnutools: config kextsymboltool setsegname doconf unifdef tcsh"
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
  xnutools) build_xnutools ;;
  qemu) build_qemu ;;
  all) build_cctools; build_mig; build_xnutools; build_qemu ;;
  *) echo "usage: $0 [cctools|mig|xnutools|qemu|all]" >&2; exit 2 ;;
esac
