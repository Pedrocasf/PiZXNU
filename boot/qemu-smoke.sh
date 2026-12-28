#!/usr/bin/env bash
# Boots PiBoot on QEMU raspi0 twice and checks the serial log for the
# milestones of the current bring-up phase:
#   raw  build/kernel.img, the file that goes on the SD card. QEMU loads raw
#        images at 0x10000 rather than 0x8000, so this also exercises PiBoot's
#        self-relocation, and it passes the command line in ATAGS like the
#        real firmware does.
#   elf  build/piboot.elf, entered at 0x8000 with no ATAGS.
# Exit status 0 means every check passed.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
qemu="$root/tools/prefix/bin/qemu-system-arm"
fail=0

run() { # name image expected-cmdline [qemu args...]
    local name=$1 image=$2 cmdline=$3 log="$root/build/serial-$1.log"
    shift 3
    rm -f "$log"
    timeout "${QEMU_TIMEOUT:-8}" "$qemu" -M raspi0 -kernel "$image" "$@" \
        -serial "file:$log" -display none -monitor none 2>/dev/null || true
    local bad=0
    for want in "Entering kernel at" "PiZXNU: XNU 1504 ARM kernel, running at virtual 0xc" \
                "machineType 0x00002835" "command line \"$cmdline\"" "uart0 (arm,pl011)" \
                "Heartbeat: ACT LED blinks at 1 Hz" "USB serial console: " \
                "atomics self-test: ok (23 checks)" "mmu self-test: ok (24 checks)" \
                "crt/string self-test: ok (53 checks)" \
                "timer/irq self-test: ok (17 checks)"; do
        if grep -aqF "$want" "$log"; then echo "ok    [$name] $want"
        else echo "FAIL  [$name] $want"; bad=1; fi
    done
    if [ $bad = 1 ]; then echo "--- $name serial log ---"; tr -d '\r' < "$log"; fail=1; fi
}

run raw "$root/build/kernel.img" "debug=0x8 serial=3 qemu-atags" -append "debug=0x8 serial=3 qemu-atags"
run elf "$root/build/piboot.elf" "debug=0x8 serial=3"
exit $fail
