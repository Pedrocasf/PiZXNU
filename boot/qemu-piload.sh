#!/usr/bin/env bash
# End-to-end test of PiBoot's load window on QEMU raspi0, over the UART (QEMU's
# DWC2 model is host-only, so USB cannot be tested here):
#   1. boot build/kernel.img and send build/mach_kernel.early with tools/piload.py;
#      the received kernel must run.
#   2. run piload again with --piboot build/kernel.img: it must ask the running
#      kernel to reset ("PZXR"), send the PiBoot image into the new load window,
#      and the received PiBoot must start and boot its embedded kernel.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
work="$root/build/piload-test"
rm -rf "$work" && mkdir -p "$work" && cd "$work"   # short socket path (108-byte limit)

timeout 40 "$root/tools/prefix/bin/qemu-system-arm" -M raspi0 -kernel "$root/build/kernel.img" \
    -append "debug=0x8 serial=3" -serial unix:uart.sock,server=on,wait=on \
    -display none -monitor none 2>qemu.err &
qpid=$!
trap 'kill $qpid 2>/dev/null || true' EXIT
for _ in $(seq 50); do [ -S uart.sock ] && break; sleep 0.1; done

piload() { timeout "$1" python3 -u "$root/tools/piload.py" --port unix:uart.sock "${@:2}" || true; }

piload 6 "$root/build/mach_kernel.early" > step1.log 2>&1
piload 20 --piboot "$root/build/kernel.img" > step2.log 2>&1

fail=0
check() { # log text
    if grep -aqF "$2" "$1"; then echo "ok    [$1] $2"; else echo "FAIL  [$1] $2"; fail=1; fi
}
check step1.log "Receiving kernel over UART"
check step1.log "Loading received Mach-O kernel"
check step1.log "Heartbeat: ACT LED blinks at 1 Hz"
check step2.log "asking the running kernel to reset"
check step2.log "[piload] reset requested, rebooting into PiBoot"
check step2.log "Receiving PiBoot image over UART"
check step2.log "Starting the received PiBoot"
check step2.log "Loading embedded Mach-O kernel"
check step2.log "Heartbeat: ACT LED blinks at 1 Hz"
[ "$(grep -ac 'PiBoot for PiZXNU' step2.log)" -ge 2 ] && echo "ok    [step2.log] received PiBoot started" \
    || { echo "FAIL  [step2.log] received PiBoot started"; fail=1; }
if [ $fail = 1 ]; then for f in step1.log step2.log qemu.err; do echo "--- $f"; tr -d '\r' < $f; done; fi
exit $fail
