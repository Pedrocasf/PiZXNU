#!/usr/bin/env bash
# Boot the full XNU kernel with the HFS+ ramdisk image attached as a raw SD
# card, and check that the BCM2835 SDHCI driver identifies it, publishes disk0
# through IOMedia and devfs, and that the kernel mounts it as the root
# filesystem.  This uses the SDHCI block path (no ATAG_INITRD2/md0).
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
log="$root/build/serial-sd.log"
src_ramdisk="${RAMDISK:-$root/build/ramdisk.img}"
sdcard="$root/build/sd-test.img"
rm -f "$log"
cp "$src_ramdisk" "$sdcard"
timeout "${QEMU_TIMEOUT:-25}" "$root/tools/prefix/bin/qemu-system-arm" \
    -M raspi0 -kernel "$root/build/kernel.full.img" \
    -drive if=sd,format=raw,file="$sdcard" \
    -append "debug=0x8 serial=3 rd=disk0" -serial "file:$log" \
    -display none -monitor none \
    2>/dev/null || true
fail=0
for want in "BCM2835SDHCI: disk0 " "(HFS)" \
            "BCM2835SDHCI: created /dev/disk0" \
            "Got boot device = IOService:/BCM2835PlatformExpert/sdhci@300000/BCM2835SDHCI/IOMedia" \
            "BSD root: disk0, major" \
            "Process 1 exec of /sbin/launchd failed, errno 2"; do
    if grep -aqF "$want" "$log"; then echo "ok    [sd] $want"
    else echo "FAIL  [sd] $want"; fail=1; fi
done
if [ $fail = 1 ]; then echo "--- SD kernel serial log ---"; tr -d '\r' < "$log"; fi
exit $fail
