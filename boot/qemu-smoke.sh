#!/usr/bin/env bash
# Boots build/piboot.elf on QEMU raspi0 and checks the serial log for the
# milestones of the current bring-up phase. Exit status 0 means all passed.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
log="$root/build/serial.log"
rm -f "$log"
timeout "${QEMU_TIMEOUT:-5}" "$root/tools/prefix/bin/qemu-system-arm" -M raspi0 \
    -kernel "$root/build/piboot.elf" -serial "file:$log" -display none -monitor none || true
fail=0
for want in "Entering kernel at" "PiZXNU: XNU 1504 ARM kernel, running at virtual 0xc" \
            "machineType 0x00002835" "uart0 (arm,pl011)" "Early boot done"; do
    if grep -qF "$want" "$log"; then echo "ok    $want"; else echo "FAIL  $want"; fail=1; fi
done
[ $fail = 0 ] || { echo "--- serial log ---"; tr -d '\r' < "$log"; }
exit $fail
