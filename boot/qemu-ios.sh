#!/usr/bin/env bash
# Boot the kernel in QEMU with a real iOS 4.2.1 root filesystem on the SD
# card. The image is made from the user's own copy and is never part of this
# repository; IOS_SD names it. QEMU's writes to it are thrown away.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
main="$(dirname "$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)")"
sd="${IOS_SD:-$main/ios-files/ios-sd.img}"
log="$root/build/serial-ios.log"
[ -f "$sd" ] || { echo "no iOS image at $sd"; exit 2; }
rm -f "$log"
timeout "${QEMU_TIMEOUT:-25}" "$root/tools/prefix/bin/qemu-system-arm" -M raspi0 \
    -kernel "$root/build/kernel.full.img" \
    -drive if=sd,format=raw,snapshot=on,file="$sd" \
    -append "debug=0x8 serial=3 rd=disk0s1 ${BOOT_ARGS:-}" -serial "file:$log" \
    -display none -monitor none 2>/dev/null || true
tr -d '\r' < "$log" | sed -n '/BSD root/,$p'
