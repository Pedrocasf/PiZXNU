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
# The test leaves a pattern on the display. Is it on the screen, and turned as a
# PC asks? On its side it gets another framebuffer. The kernel must be running.
check_screen() {
    python3 - "$tmp" "$root/build/screen-0.ppm" <<'EOF'
import os, socket, sys, time
tmp, out = sys.argv[1:]
console, monitor = socket.socket(socket.AF_UNIX), socket.socket(socket.AF_UNIX)
console.connect(tmp + "/serial")
monitor.connect(tmp + "/monitor")
monitor.settimeout(5)
def prompt():
    got = b""
    while not got.endswith(b"(qemu) "):
        got += monitor.recv(4096)
prompt()
colours = ((1, 0, 0), (0, 1, 0), (0, 0, 1), (1, 1, 1))
def pattern(x, y):
    edge = x < 2 or x > 317 or y < 2 or y > 477
    return (255,) * 3 if edge else tuple(c * (x * 4 // 5) for c in colours[y // 120])
def look(turn, pixel):
    """What is wrong with the screen, or None."""
    if os.path.exists(out):
        os.unlink(out)
    monitor.sendall(f"screendump {out}\n".encode())
    prompt()
    kind, size, _, data = open(out, "rb").read().split(b"\n", 3)
    width, height = map(int, size.split())
    across, down = (480, 320) if turn in (1, 3) else (320, 480)
    left, top = (width - across) // 2, (height - down) // 2
    if kind != b"P6" or left < 0 or top < 0 or min(left, top) > 1:
        return f"the screen has {width}x{height}"
    bad = 0
    for y in range(down):
        for x in range(across):
            at = ((top + y) * width + left + x) * 3
            bad += tuple(data[at:at + 3]) != pattern(*pixel(x, y))
    return f"{bad} wrong pixels" if bad else None
# Each turn, in quarters clockwise, and which pixel is then at x, y.
for turn, name, pixel in ((0, "", lambda x, y: (x, y)),
                          (1, ", turned right", lambda x, y: (y, 479 - x)),
                          (3, ", turned left", lambda x, y: (319 - y, x)),
                          (2, ", upside down", lambda x, y: (319 - x, 479 - y)),
                          (4, ", upright again", lambda x, y: (x, y))):
    if name:
        console.sendall(b"\x10r%d" % turn)
    for _ in range(5):
        time.sleep(0.2)
        wrong = look(turn, pixel)
        if not wrong:
            break
    if wrong:
        sys.exit(f"FAIL  [syscalls] the display{name}: {wrong}; see {out}")
    print(f"ok    [syscalls] the display shows the test's picture{name}")
EOF
}
trap 'kill $qemu $input 2>/dev/null || true; rm -rf "${tmp:?}"' EXIT
for _ in $(seq $((${QEMU_TIMEOUT:-50} * 2))); do
    sleep 0.5
    [ ! -f "$raw" ] || python3 -B "$root/tools/pi_net.py" < "$raw" > "$log"
    if [ -z "${tapped:-}" ] && grep -aq "waiting for a tap" "$log" 2>/dev/null; then
        tapped=1
        check_screen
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
