#!/usr/bin/env bash
# Boot the full XNU kernel with an MBR disk whose second primary partition is
# the HFS+ test volume, and check that the SDHCI driver finds the MBR
# partitions, selects the HFS+ partition through Content=Apple_HFS, and
# mounts it as disk0s2.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
log="$root/build/serial-sd-mbr.log"
src_ramdisk="${RAMDISK:-$root/build/ramdisk.img}"
image="$root/build/sd-mbr.img"
rm -f "$log"
python3 "$root/tools/make-mbr-sd.py" --hfs "$src_ramdisk" --output "$image"
timeout "${QEMU_TIMEOUT:-25}" "$root/tools/prefix/bin/qemu-system-arm" \
    -M raspi0 -kernel "$root/build/kernel.full.img" \
    -drive if=sd,format=raw,file="$image" \
    -append "debug=0x8 serial=3" -serial "file:$log" \
    -display none -monitor none \
    2>/dev/null || true
fail=0
for want in "BCM2835SDHCI: disk0 " "MBR, 2 partitions" \
            "BCM2835SDHCI: disk0s2 type 0xaf, " "(HFS)" \
            "BCM2835SDHCI: created /dev/disk0" \
            "BCM2835SDHCI: created /dev/disk0s2" \
            "Got boot device = IOService:" "IOMedia/IOMedia" \
            "BSD root: disk0s2, major" \
            "Process 1 exec of /sbin/launchd failed, errno 2"; do
    if grep -aqF "$want" "$log"; then echo "ok    [sd-mbr] $want"
    else echo "FAIL  [sd-mbr] $want"; fail=1; fi
done
if [ $fail = 1 ]; then echo "--- SD MBR kernel serial log ---"; tr -d '\r' < "$log"; fi
exit $fail
