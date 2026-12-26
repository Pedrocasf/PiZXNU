#!/usr/bin/env bash
# Boot the full XNU kernel on QEMU raspi0 with user/systest.c as process 1
# (build/ramdisk.sys.img) and check its result: BSD system calls, Mach traps,
# fork, exec, and faults in user programs.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
raw="$root/build/serial-syscalls.raw"
log="$root/build/serial-syscalls.log"	# without what the network sent
tmp="$(mktemp -d /tmp/pzmon.XXXXXX)"	# short, as a socket's path must be
rm -f "$log" "$raw"
"$root/tools/prefix/bin/qemu-system-arm" -M raspi0 \
    -kernel "$root/build/kernel.full.img" -initrd "$root/build/ramdisk.sys.img" \
    -append "debug=0x8 serial=3" -serial chardev:console \
    -chardev "socket,id=console,path=$tmp/serial,server=on,wait=off,logfile=$raw" \
    -display none -monitor "unix:$tmp/monitor,server=on,wait=off" 2>/dev/null &
qemu=$!
input=
trap 'kill $qemu $input 2>/dev/null || true; rm -rf "${tmp:?}"' EXIT
for _ in $(seq $((${QEMU_TIMEOUT:-30} * 2))); do
    sleep 0.5
    [ ! -f "$raw" ] || python3 -B "$root/tools/pi_net.py" < "$raw" > "$log"
    if [ -z "${tapped:-}" ] && grep -aq "waiting for a tap" "$log" 2>/dev/null; then
        tapped=1
        python3 "$root/tools/piload.py" --port "unix:$tmp/serial" --attach \
            --input "0:tap 80 120" --net --net-echo < /dev/null > /dev/null 2>&1 &
        input=$!
    fi
    grep -aqE "syscall self-test: (ok|FAILED [0-9]+ of)|panic\(" "$log" 2>/dev/null && break
done
if grep -aqF "syscall self-test: ok (" "$log"; then
    tr -d '\r' < "$log" | grep -a "syscall self-test: ok" | sed 's/^/ok    [syscalls] /'
else
    echo "FAIL  [syscalls] syscall self-test"; echo "--- serial log ---"
    tr -d '\r' < "$log" | tail -60; exit 1
fi
if grep -aqF "syscall self-test: tap received" "$log"; then
    echo "ok    [syscalls] a tap sent over the console arrives"
else
    echo "FAIL  [syscalls] a tap sent over the console"; exit 1
fi
if grep -aq "syscall self-test: network [0-9]* KB/s" "$log"; then
    echo "ok    [syscalls] 512 KB go to the PC and back over the network"
else
    echo "FAIL  [syscalls] the network"; exit 1
fi
# QEMU has no HDMI sound, but the driver tells what it would have played.
if grep -aqE "IOAudio2Device: played [89][0-9]{4} frames, loudest [78][0-9]{3}, late 0 times" "$log"; then
    echo "ok    [syscalls] the test's notes reach the sound output"
else
    echo "FAIL  [syscalls] the test's notes"; grep -a "Audio" "$log" || true; exit 1
fi
# The test leaves a pattern on the display: is it on the screen?
python3 "$root/tools/qemu-screen.py" "$tmp/monitor" "$root/build" 0
python3 - "$root/build/screen-0.ppm" <<'EOF'
import sys
kind, size, _, data = open(sys.argv[1], "rb").read().split(b"\n", 3)
width, height = map(int, size.split())
left, top = (width - 320) // 2, (height - 480) // 2
colours = ((1, 0, 0), (0, 1, 0), (0, 0, 1), (1, 1, 1))
bad = kind != b"P6" or left < 0 or top < 0
for y in range(480 if not bad else 0):
    for x in range(320):
        edge = x < 2 or x > 317 or y < 2 or y > 477
        want = (255,) * 3 if edge else tuple(c * (x * 4 // 5) for c in colours[y // 120])
        at = ((top + y) * width + left + x) * 3
        bad += tuple(data[at:at + 3]) != want
if bad:
    sys.exit(f"FAIL  [syscalls] {int(bad)} wrong pixels in {sys.argv[1]}")
print("ok    [syscalls] the display shows the test's picture")
EOF
