#!/usr/bin/env bash
# Boot the full XNU kernel on QEMU raspi0 with user/systest.c as process 1
# (build/ramdisk.sys.img) and check its result: BSD system calls, Mach traps,
# fork, exec, and faults in user programs.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
log="$root/build/serial-syscalls.log"
rm -f "$log"
"$root/tools/prefix/bin/qemu-system-arm" -M raspi0 \
    -kernel "$root/build/kernel.full.img" -initrd "$root/build/ramdisk.sys.img" \
    -append "debug=0x8 serial=3" -serial "file:$log" \
    -display none -monitor none 2>/dev/null &
qemu=$!
trap 'kill $qemu 2>/dev/null || true' EXIT
for _ in $(seq $((${QEMU_TIMEOUT:-30} * 2))); do
    sleep 0.5
    grep -aqE "syscall self-test: (ok|FAILED [0-9]+ of)|panic\(" "$log" 2>/dev/null && break
done
if grep -aqF "syscall self-test: ok (" "$log"; then
    tr -d '\r' < "$log" | grep -a "syscall self-test: ok" | sed 's/^/ok    [syscalls] /'
else
    echo "FAIL  [syscalls] syscall self-test"; echo "--- serial log ---"
    tr -d '\r' < "$log" | tail -60; exit 1
fi
