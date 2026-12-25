#!/usr/bin/env bash
# Boot build/kernel.sd.img, the SD-card PiBoot image with the full kernel and
# the HFS+ ramdisk embedded, with no QEMU -initrd. Checks that PiBoot uses the
# embedded ramdisk and that the kernel mounts it as md0 and reaches the normal
# init exec attempt.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
log="$root/build/serial-sd-embedded.log"
sdimage="$root/build/sd-embedded.img"
rm -f "$log"
cp "$root/build/ramdisk.img" "$sdimage"
timeout "${QEMU_TIMEOUT:-30}" "$root/tools/prefix/bin/qemu-system-arm" \
    -M raspi0 -kernel "$root/build/kernel.sd.img" \
    -drive if=sd,format=raw,file="$sdimage" \
    -append "debug=0x8 serial=3" -serial "file:$log" \
    -display none -monitor none \
    2>/dev/null || true
fail=0
for want in "Initrd from embedded image:" \
            "Command line: debug=0x8 serial=3 rd=md0" \
            "PiZXNU: XNU 1504 ARM kernel, running at virtual 0xc" \
            "PiZXNU: starting Mach" "Darwin Kernel Version 10.8.0" \
            "bsd_autoconf: calling kminit" "BCM2835SDHCI: created /dev/disk0" \
            "BSD root: md0" \
            "Process 1 exec of /sbin/launchd failed, errno 2"; do
    if grep -aqF "$want" "$log"; then echo "ok    [sd-embedded] $want"
    else echo "FAIL  [sd-embedded] $want"; fail=1; fi
done
if [ $fail = 1 ]; then echo "--- embedded-ramdisk kernel serial log ---"; tr -d '\r' < "$log"; fi
exit $fail
