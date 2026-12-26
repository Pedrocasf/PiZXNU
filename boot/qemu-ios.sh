#!/usr/bin/env bash
# Boot the kernel in QEMU with a real iOS 4.2.1 root filesystem on the SD
# card. The image is made from the user's own copy and is never part of this
# repository; IOS_SD names it. QEMU's writes to it are thrown away, unless
# IOS_SD_WRITE=1. IOS_SCREEN="20 40" saves what the screen shows after 20 and
# 40 seconds, as build/screen-<seconds>.ppm. IOS_CARD=<image> boots a card
# made for a real Pi, with the kernel's image as it is in the card's files.
# IOS_INPUT="60:home;62:tap 160 240" presses buttons and touches the screen;
# see tools/pi_input.py. IOS_OUT=<directory> puts the log and the pictures
# there, for several at once. IOS_NET=1 shares this computer's network with
# iOS; what it connects to goes to net.log. IOS_NET_ARGS=--net-https adds that.
# IOS_PICTURE=<file.png>, with either, keeps there the screen a PC is sent.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
main="$(dirname "$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)")"
sd="${IOS_SD:-$main/ios-files/ios-sd.img}"
out="${IOS_OUT:-$root/build}"
mkdir -p "$out"
log="$out/serial-ios.log"
kernel="$root/build/kernel.full.img"
args=(-append "debug=0x8 serial=3 rd=disk0s1 iosdev=${IOS_DEVICE:-N72DEV,iPod2,1} ${BOOT_ARGS:-}")
if [ -n "${IOS_CARD:-}" ]; then
    # No -append: the real firmware passes no arguments either.
    sd="$IOS_CARD"
    kernel="$root/build/sdcard-ios/kernel.img"
    args=()
fi
snapshot=on
[ "${IOS_SD_WRITE:-0}" = 1 ] && snapshot=off
[ -f "$sd" ] || { echo "no iOS image at $sd"; exit 2; }
rm -f "$log"
monitor="none"
# A socket's path must be short, so not in build/.
tmp="$(mktemp -d /tmp/pzmon.XXXXXX)"
trap 'rm -rf "${tmp:?}"' EXIT
if [ -n "${IOS_INPUT:-}" ] || [ "${IOS_NET:-0}" = 1 ]; then
    [ -z "${IOS_INPUT:-}" ] || python3 "$root/tools/pi_input.py" "$IOS_INPUT" > /dev/null	# is it valid?
    net=()
    [ "${IOS_NET:-0}" != 1 ] || net=(--net --net-log ${IOS_NET_ARGS:-})
    [ -z "${IOS_PICTURE:-}" ] || net+=(--screen "$IOS_PICTURE")
    python3 "$root/tools/piload.py" --port "unix:$tmp/serial" --attach \
        --input "${IOS_INPUT:-}" ${net[@]+"${net[@]}"} < /dev/null > /dev/null 2> "$out/net.log" &
    trap 'kill %1 2>/dev/null || true; rm -rf "${tmp:?}"' EXIT
fi
if [ -n "${IOS_SCREEN:-}" ]; then
    monitor="unix:$tmp/monitor,server=on,wait=off"
    python3 "$root/tools/qemu-screen.py" "$tmp/monitor" "$out" $IOS_SCREEN &
fi
timeout "${QEMU_TIMEOUT:-25}" "$root/tools/prefix/bin/qemu-system-arm" -M raspi0 \
    -kernel "$kernel" \
    -drive if=sd,format=raw,snapshot=$snapshot,file="$sd" \
    "${args[@]}" \
    -chardev "socket,id=console,path=$tmp/serial,server=on,wait=off,logfile=$log" \
    -serial chardev:console \
    -display none -monitor "$monitor" ${QEMU_ARGS:-} 2>/dev/null || true
python3 -B "$root/tools/pi_net.py" < "$log" | tr -d '\r' | sed -n '/BSD root/,$p'
