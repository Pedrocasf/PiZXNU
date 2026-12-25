#!/usr/bin/env bash
# Boot the kernel in QEMU with a real iOS 4.2.1 root filesystem on the SD
# card. The image is made from the user's own copy and is never part of this
# repository; IOS_SD names it. QEMU's writes to it are thrown away, unless
# IOS_SD_WRITE=1. IOS_SCREEN="20 40" saves what the screen shows after 20 and
# 40 seconds, as build/screen-<seconds>.ppm. IOS_CARD=<image> boots a card
# made for a real Pi, with the kernel's image as it is in the card's files.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
main="$(dirname "$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)")"
sd="${IOS_SD:-$main/ios-files/ios-sd.img}"
log="$root/build/serial-ios.log"
kernel="$root/build/kernel.full.img"
args=(-append "debug=0x8 serial=3 rd=disk0s1 iosdev=${IOS_DEVICE:-N72AP,iPod2,1} ${BOOT_ARGS:-}")
if [ -n "${IOS_CARD:-}" ]; then
    # No -append: the real firmware passes no arguments either.
    sd="$IOS_CARD"
    kernel="$root/build/sdcard-ios/kernel.img"
    args=()
fi
snapshot=on
[ "${IOS_SD_WRITE:-0}" = 1 ] && snapshot=off
[ -f "$sd" ] || { echo "no iOS image at $sd"; exit 2; }
rm -f "$log"
monitor="none"
if [ -n "${IOS_SCREEN:-}" ]; then
    # A socket's path must be short, so not in build/.
    socket="$(mktemp -d /tmp/pzmon.XXXXXX)/monitor"
    monitor="unix:$socket,server=on,wait=off"
    trap 'rm -rf "$(dirname "${socket:?}")"' EXIT
    python3 "$root/tools/qemu-screen.py" "$socket" "$root/build" $IOS_SCREEN &
fi
timeout "${QEMU_TIMEOUT:-25}" "$root/tools/prefix/bin/qemu-system-arm" -M raspi0 \
    -kernel "$kernel" \
    -drive if=sd,format=raw,snapshot=$snapshot,file="$sd" \
    "${args[@]}" -serial "file:$log" \
    -display none -monitor "$monitor" 2>/dev/null || true
tr -d '\r' < "$log" | sed -n '/BSD root/,$p'
