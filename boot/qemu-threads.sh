#!/usr/bin/env bash
# Boot the full XNU kernel on QEMU raspi0 with threadtest=1 and check the
# result of osfmk/arm/thread_test.c: context switches, continuations and
# stack handoff, kernel preemption, and ARM and Thumb code in user mode.
# Stops as soon as the result is known.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
log="$root/build/serial-threads.log"
rm -f "$log"
"$root/tools/prefix/bin/qemu-system-arm" -M raspi0 \
    -kernel "$root/build/kernel.full.img" -initrd "$root/build/ramdisk.img" \
    -append "debug=0x8 serial=3 threadtest=1" -serial "file:$log" \
    -display none -monitor none 2>/dev/null &
qemu=$!
trap 'kill $qemu 2>/dev/null || true' EXIT
for _ in $(seq $((${QEMU_TIMEOUT:-30} * 2))); do
    sleep 0.5
    grep -aqE "thread self-test: (ok|FAILED [0-9]+ of)|panic\(" "$log" 2>/dev/null && break
done
if grep -aqF "thread self-test: ok (" "$log"; then
    tr -d '\r' < "$log" | grep -a "thread self-test: ok" | sed 's/^/ok    [threads] /'
else
    echo "FAIL  [threads] thread self-test"; echo "--- serial log ---"
    tr -d '\r' < "$log" | tail -60; exit 1
fi
