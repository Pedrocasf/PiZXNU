#!/usr/bin/env bash
# Boot the full XNU mach_kernel (build/kernel.full.img) with the HFS+ ramdisk
# on QEMU raspi0 and check that it gets through Mach start-up, IOKit and
# BSD_init, mounts the ramdisk root, and reaches the init exec attempt. The
# point of the test is the path through kernel_bootstrap -> load_context ->
# kernel threads -> PE_init_iokit/StartIOKit (C++ constructors, OSKext) ->
# bsd_init -> mdev/HFS+ -> bsd_ast -> load_init_program.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
log="$root/build/serial-full.log"
ramdisk="${RAMDISK:-$root/build/ramdisk.img}"
rm -f "$log"
timeout "${QEMU_TIMEOUT:-20}" "$root/tools/prefix/bin/qemu-system-arm" \
    -M raspi0 -kernel "$root/build/kernel.full.img" \
    -initrd "$ramdisk" \
    -append "debug=0x8 serial=3" -serial "file:$log" -display none -monitor none \
    2>/dev/null || true
fail=0
for want in "PiZXNU: XNU 1504 ARM kernel, running at virtual 0xc" \
            "PiZXNU: starting Mach" "Darwin Kernel Version 10.8.0" \
            "calling load_context - done" "calling kdp_init" \
            "MAC Framework successfully initialized" \
            "bsd_autoconf: calling kminit" "BSD root: md0" \
            "Process 1 exec of /sbin/launchd failed, errno 2"; do
    if grep -aqF "$want" "$log"; then echo "ok    [full] $want"
    else echo "FAIL  [full] $want"; fail=1; fi
done
if [ $fail = 1 ]; then echo "--- full kernel serial log ---"; tr -d '\r' < "$log"; fi
exit $fail
