# Testing on a real Raspberry Pi Zero / Zero W

This file describes booting on a real Pi Zero. The default `make sdcard`
target builds the phase-1 bring-up kernel described below: PiBoot loads the
Mach-O kernel, the kernel turns the MMU on, prints what it was handed, and
then blinks the green ACT LED forever while serving its consoles. To boot the
full XNU kernel with the HFS+ ramdisk, use `make sdcard-full` and see the
section below.

**Status:** verified on a real Pi Zero on 2026-12-18: the phase-1 LED
heartbeat and USB console, which enumerated and showed the boot output. The
GPIO serial port has since been used to capture the full-kernel boot log.
The full-kernel/ramdisk path is still being brought up on hardware.

**Full-kernel hardware run (2026-12-20):** the full kernel booted through BSD
and the BCM2835 SDHCI driver found a 32 GB card's MBR with one FAT32
partition, but the firmware passed no ATAGS (`PiBoot ... atags 0x00000000`)
with the `initramfs` config line, so PiBoot never received the ramdisk and
the kernel waited for an HFS+ root. The USB console driver initialized
(`USB serial console: waiting for host`), but the host did not enumerate the
device (fixed on 2026-12-25, see below). The SD-card PiBoot image now embeds the HFS+ ramdisk, so PiBoot
does not depend on the firmware passing ATAGS for it.

**USB fix and thread test (2026-12-25):** on a Pi Zero v1.3 (revision 900093)
the firmware left the USB PHY set up for host mode, so the D+ pull-up never
appeared and the host saw nothing. `pe_usbserial.c` now writes PHY registers
0x15 and 0x18 over MDIO before connecting. With that, PiBoot received the
full kernel over USB and `threadtest=2` reported
`thread self-test: ok (21 checks)` on the board. Why USB worked without this
on 2026-12-18 and 19 is not known.

To run the system call test on the board: `make systest-image`, then
`tools/piload --net --net-echo --piboot build/kernel.sys.img`.

## Full kernel and HFS+ ramdisk

`make sdcard-full` builds `build/sdcard-full/` with the firmware files,
`cmdline.txt`, the base `config.txt`, and a `kernel.img` that is the full
PiBoot image with the full XNU kernel **and the HFS+ ramdisk embedded**. The
card does not need a separate `ramdisk.img`. The image is larger (~8.8 MB)
because the ramdisk is inside it. On the real Pi the firmware passed no ATAGS
(`PiBoot ... atags 0x00000000`) with both the `initramfs` and the legacy
`ramfsfile`/`ramfsaddr` config lines, so PiBoot now carries the ramdisk
itself.

PiBoot uses the embedded ramdisk when no ATAG initrd is present, copies it
after the kernel, passes `/chosen/memory-map` `RAMDisk` to XNU, and appends
`rd=md0` to the command line. The normal `make full` PiBoot image (used by
the QEMU tests) still takes its initrd through ATAG_INITRD2. The kernel
creates `md0`, mounts the HFS+ volume read-only, mounts devfs on `/dev`,
starts the init process, and then stops with:

```
Process 1 exec of /sbin/launchd failed, errno 2
```

The generated ramdisk is a minimal HFS+ volume containing only the root
folder and `/dev`; it has no userland yet. The full kernel does not blink the
ACT LED, so use the serial or USB console to follow it. `make test-sd-embedded`
boots this embedded-ramdisk SD image in QEMU with an SD card attached
(matching the real hardware) and checks that the kernel mounts `md0`.

## SDHCI disk

The full kernel contains a BCM2835 EMMC/SDHCI driver. It probes the
controller, identifies the card, and exposes the whole microSD card as `disk0`
and `/dev/disk0`. The driver is in the full kernel image, so it is active
whenever that kernel runs; the storage path has so far been verified in QEMU,
not on the real board.

The driver parses the four primary MBR entries and exposes valid partitions
as `disk0s1`–`disk0s4`. It checks offset 1024 of each partition for HFS/HFS+;
a partition with the HFS+ signature gets `Content = Apple_HFS` and the
default root selection can find it. This is the useful layout on a real Pi:
an MBR card with a FAT boot partition (for the firmware) and an HFS+ root
partition (type `0xAF`). The boot partition still needs no kernel support
for booting; there is no FAT driver.

GPT and extended/logical partitions are not supported. `make sdcard-full`
still uses the HFS+ ramdisk for `/` because the userland side is not ready
yet; once it is, the HFS+ partition on the card can become the root.

`make test-sd` checks the raw whole-card path in QEMU, and `make test-sd-mbr`
checks the primary-MBR partition path with a FAT partition and an HFS+
partition.

## A card with iOS on it

This needs your own decrypted iOS 4.2.1 system image (HFSX). Neither it nor
the card image may be added to this repository; `ios-files/` is ignored by Git.

`tools/install-sd` does all of this section: it builds the tools if they are
missing, then the kernel with the OpenGL ES engine, makes the card's image and
writes it. Before it erases a card it shows which one and waits for the word
`ERASE`; then Windows asks for permission, because only an administrator may
write to a whole disk. It reads everything back afterwards. It takes only
USB, SD and MMC disks of 1 to 300 GB that Windows doesn't run from. The image
has 128 MB for apps and data; after writing it, the script makes that
partition fill the card.

`tools/install-sd --grow` does only that last step, for a card made before the
script did it. Nothing in the partition moves: HFS+ gets a longer map of its
blocks, a new copy of its header at the end, and the new size. A copy of the
partition as it was goes to `ios-files/card-data-<date>.img` first (the card's
first 4 KB, then the partition). The header is written last, so that iOS can
use the card at its old size if this is interrupted; running it again finishes
the job.

`tools/install-sd --update` changes only `kernel.img` on such a card, so apps
and data stay; the kernel before it is kept as `kernel.old`. Outside
Windows/WSL the script stops at the image, for another program to write.

By hand it goes like this:

```
make sdcard-ios
python3 tools/make-ios-sd.py --system ios-files/img/5.hfsx \
    --boot build/sdcard-ios -o ios-files/ios-card.img
IOS_CARD=ios-files/ios-card.img IOS_SCREEN="62 68" boot/qemu-ios.sh
```

The image has three partitions: FAT32 with the firmware and `kernel.img`, the
iOS system, and its data. Write it to the whole card (1 GB or more) with a
tool such as Raspberry Pi Imager ("Use custom"). **This erases the card.**

The firmware reads the first partition, but iOS wants its volumes at `disk0s1`
and `disk0s2`. With the boot argument `hfsfirst=1` the SD driver numbers the
HFS partitions first. This and the other arguments are inside `kernel.img`
(`IOS_ARGS` in the Makefile), because the firmware passes none.

iOS turns the screen off about 10 seconds after its lock screen appears;
the log then says `AppleM2CLCD: turned off`. This happened on a real Pi Zero
v1.3 on 2026-12-25, about 80 to 120 seconds after the start.

Unplugging the Pi leaves the data volume "dirty", so the next start takes
longer: iOS checks both volumes in full first. If that check fails, launchd
restarts the machine, over and over.

New kernels don't need the card: `tools/piload --piboot build/kernel.ios.img`
restarts the running system and sends one over USB.

The PC can touch the screen and press the buttons over the same USB cable:

```sh
tools/piload --attach --touch                       # Windows/WSL: a window
tools/piload --attach --input "0:home;2:slide 55 432 290 432 0.8"   # unlock
```

`--touch` opens a window with the iPod's screen, as the kernel sends it over
the same cable (an older kernel sends none: the window stays grey). The mouse
is the finger, and there are Home, Power and volume buttons below. `--input` does the
same by script (`tools/pi_input.py` lists the actions; points are in iOS's
320x480 pixels). Leave out `--attach` to send a kernel first; times then count
from the moment it is sent. When iOS has turned its screen off, Home or Power
turns it on again and a touch does not, as on an iPod.

Sound comes from the HDMI screen: its speakers, or its headphone socket.
Unlocking plays a click, and the volume buttons work. When a sound ends, the
log says how it went, such as
`IOAudio2Device: played 245428 frames, loudest 583, late 0 times`. "Loudest" is
what was sent, after volume and mute, of at most 32767; 0 means silence. `HDMI sound: scheduler ... packets ...` appears
at the start; if the packets are 0, the firmware found no sound on the screen,
and `hdmi_drive=2` in `config.txt` may turn it on.

Type in the touch window to type on the Pi, whatever the PC's keyboard layout.
Accents work, the arrows move the cursor, and Ctrl with a letter is Command
(Ctrl-A, C, X, V). iOS hides its own keyboard from the first key on, and shows
it again when the window closes.

`--net` shares the PC's network with the Pi, for as long as piload runs:

```sh
tools/piload --attach --touch --net
```

iOS connects by itself, a few seconds later. There is no Wi-Fi symbol, as this
is not Wi-Fi. Nothing outside can connect to the Pi, but the Pi can reach the
internet and your local network. `--net-log` also lists the names and addresses
it connects to; iOS contacts Apple's servers on its own. On Windows `--net`
needs WSL.

Most `https` sites refuse iOS 4.2.1, whose encryption is too old. With
`--net-https` the PC does the encryption for it:

```sh
tools/piload --attach --touch --net-https
```

Once, open `http://pi.home` in Safari on the Pi, tap "Install the
certificate", then Install, twice. **The PC then sees all that iOS sends to
secure sites, passwords too.** piload keeps and logs none of it, but better not
use accounts that matter: the keychain on the card isn't protected either. The
certificate's key is in `~/.local/share/pizxnu` on the PC; whoever has it can
pretend to be any site to this iOS, so don't share it. To undo it, remove the
profile in Settings, General, Profiles. Without `--net-https`, secure sites are
as they were. Many pages look wrong, as Safari is from 2010.

A card made before 2026-12-26 says "could not be imported". Repair it once,
with the Pi connected; it keeps your data. Then restart the Pi:

```sh
make ios-repair-image && tools/piload --piboot build/kernel.repair.img
```

Weather and Stocks asked a server of Apple's that no longer answers. With
`--net-apps` the PC answers instead:

```sh
tools/piload --attach --touch --net-https --net-apps
```

The weather comes from Open-Meteo, and prices, charts and news from Yahoo
Finance. They see your internet address and the cities and stocks in the two
apps. Yahoo's service isn't an official one and may stop working. Market value,
price/earnings and dividend stay empty, and so does YHOO, which no longer
exists. For °C, tap the ⓘ in Weather. Links open in Safari and need `--net-https`. Of Apple's other online
apps, Maps works; YouTube and the App Store don't, as their servers have
changed.

The Pi has no clock of its own. `tools/piload` tells it the time whenever it is
connected, also with `--attach`; started without a PC, iOS goes on from when it
was last used. Choose your time zone once, in Settings, General, Date & Time:
until then iOS shows UTC. A time set there by hand is put right again while
`piload` is connected. The battery always shows full and plugged in.

If iOS seems stuck, Ctrl-T on the console (or `tools/piload --status 60`)
prints a report on every thread: state, what it waits for, user and kernel
addresses. It comes from its own timer interrupt, which also answers the USB
host, so it works even when nothing else runs.

## What you need

- A Pi Zero, Zero W, or Zero WH (BCM2835). **Not** a Zero 2 W.
- A microSD card. Any size; only a small FAT32 partition is used, and it is
  erased.
- To see text, either:
  - a micro-USB **data** cable from the Pi's "USB" port to your computer (the
    USB console; nothing else needed), or
  - a **3.3 V** USB-to-serial adapter (FTDI, CP2102, CH340, ...) on the GPIO
    header. A 5 V adapter can damage the Pi.

With neither, you can still tell how far it got from the LED.

## 1. Prepare the SD card

```sh
make sdcard
```

This creates `build/sdcard/`:

| File | What it is |
| --- | --- |
| `bootcode.bin`, `start.elf`, `fixup.dat` | Raspberry Pi GPU firmware, release `1.20260915` |
| `LICENCE.broadcom` | the firmware's licence, which must go with it |
| `config.txt` | firmware settings (`boot/config.txt`) |
| `cmdline.txt` | the kernel command line, which reaches the kernel through PiBoot |
| `kernel.img` | PiBoot with the kernel inside: the same bytes `make test` boots in QEMU |

Format the card as **FAT32** (one partition, MBR) and copy those files to its
root. From Windows, the folder is at:

```
\\wsl.localhost\Debian\home\pedrocasf\PiZXNU\.claude\worktrees\xnu-kernel-raspberry-pi-zero-2749fe\build\sdcard
```

(If you copy the repository elsewhere, it's `build\sdcard` in that copy.)

A card that already has Raspberry Pi OS on it works too: back up its boot
partition, then replace `kernel.img`, `config.txt` and `cmdline.txt` there
and delete any other `kernel*.img`.

## 2a. USB console (no adapter)

The Pi Zero has two micro-USB sockets. The one at the board's edge, marked
**PWR IN**, only supplies power. The one nearer the middle, marked **USB**, is
the SoC's USB OTG port. Plug a micro-USB *data* cable into **USB** and the
other end into your computer; many cables are charge-only and won't work.
That one cable also powers the Pi, so leave PWR IN empty.

A few seconds after power-on (the firmware takes most of that) the kernel connects as a USB serial device,
"PiZXNU console" (USB ID `1209:0001`). Your computer has the driver built in:

| Computer | Where it appears |
| --- | --- |
| Windows 10/11 | a new COM port under *Ports (COM & LPT)* in Device Manager, as "USB Serial Device" |
| Linux | `/dev/ttyACM0` (use `dmesg` to confirm); open it with `screen /dev/ttyACM0` |
| macOS | `/dev/cu.usbmodem*`; open it with `screen /dev/cu.usbmodem* 115200` |

Open it with any terminal (PuTTY on Windows: connection type Serial, the new
COM port). The baud rate doesn't matter over USB. Everything printed since
power-on is buffered, so opening the port late loses nothing: you get
PiBoot's log first, then the kernel's. Characters you type are echoed back.

## 2b. Sending kernels over USB (no SD card swaps)

The SD card only needs PiBoot once. After that, every new kernel goes over the
USB cable from section 2a:

```sh
make early && tools/piload
```

`tools/piload` sends `build/mach_kernel.early` and then shows the console
(output and typing), following the port as the Pi re-enumerates. It works
from WSL (it runs `tools/piload.ps1` in Windows PowerShell, which owns the COM
port), on Windows directly (`powershell -ExecutionPolicy Bypass -File
tools\piload.ps1 build\mach_kernel.early`) and on Linux or macOS
(`tools/piload.py`, standard library only). Close any other terminal that has
the port open first; piload says so if one does.

How it works: for 3 seconds after power-on (the LED flickers quickly) PiBoot
opens a *load window* on the USB console and the GPIO UART. If a host sends
an image in that time, PiBoot checks its CRC and boots it instead of the
kernel built into `kernel.img`; otherwise it boots the built-in one as before.
If the Pi is already running a PiZXNU kernel, piload first sends it `PZXR`,
which makes it reset the board through the watchdog, so you never have to
replug the cable. Received kernels last until the next reset: the SD card is
never written.

- `tools/piload --piboot` sends a whole `build/kernel.img`, i.e. a new
  PiBoot (with its own built-in kernel), and starts it. Use this to try
  PiBoot changes; copy `kernel.img` to the card only to keep them.
- `piload=<seconds>` in `cmdline.txt` changes the window (`piload=0` turns
  it off). The window also stays open 3 s past the moment the host opens the
  port, so a slow enumeration doesn't miss it.
- Verified on a Pi Zero (rev 900093) from WSL: reset by `PZXR`, kernel and
  PiBoot images over USB at about 430 KB/s, console followed across each
  re-enumeration.
- Over the GPIO UART it works too (`tools/piload.py --port /dev/ttyUSB0`),
  at about 11 KB/s. `make test` exercises this path on QEMU.

### Thread and user-mode test

```sh
make threadtest-image
tools/piload --piboot build/kernel.threads.img
```

This sends a PiBoot with the full kernel, which adds `threadtest=2` to its
command line (the real firmware may not pass `cmdline.txt`). The kernel runs
`osfmk/arm/thread_test.c`, then stops with the consoles alive and repeats the
result whenever the port is opened. It should end with
`thread self-test: ok (21 checks)`. ACT LED: a short blink once a second
means passed, 5 Hz means failed or panicked.

Any panic of the full kernel now ends the same way: the panic text is
repeated over USB, and `tools/piload` can reset the board. Without a USB
cable the image also works copied to the card as `kernel.img`.

### If USB does not connect: the diagnostic loader

`make usbdiag-image` builds `build/kernel.usbdiag.img`; copy it to the card as
`kernel.img`. Its load window never closes, and it retries the USB console
every few seconds with a different set-up. The ACT LED repeats how far the best
attempt got, as a number of blinks and a pause:

| Blinks | Meaning |
| --- | --- |
| 1 | the firmware refused to power the USB block |
| 2 | the controller did not start |
| 3 | connected, but no USB voltage reported |
| 4 | voltage reported, but no bus reset |
| 5 | bus reset seen, but no request; also a data line that stays low |
| 6 | requests seen, but not configured |
| solid on | connected: `tools/piload` can send an image |

The UART and USB logs name the set-up and dump the controller's registers.
QEMU has no USB device mode, so there it always stops at 2.

## 2c. Serial adapter on the GPIO header (alternative)

Using the 40-pin header, with pin 1 the corner pin next to the SD card slot:

| Pi pin | Signal | Adapter |
| --- | --- | --- |
| 6 | GND | GND |
| 8 | GPIO 14, TXD | RX |
| 10 | GPIO 15, RXD | TX |

Leave the adapter's power pin disconnected and power the Pi from its own USB
power port. Open a terminal at **115200 baud, 8N1, no flow control**: PuTTY
on Windows (with the adapter's COM port), or `screen /dev/ttyUSB0 115200`
on Linux.

## 3. Boot and compare

Over the serial adapter, start the terminal first, then power the Pi. Over
USB, power the Pi and then open the new port. You should see roughly this
(this is QEMU's output with a real board's revision code filled in. The board
revision is `900092` or `900093` for a Zero and `9000c1` for a Zero W; the
SCTLR value may differ slightly, since the firmware sets some bits differently
from QEMU):

```
PiBoot for PiZXNU (BCM2835), machine c42, atags 0x00000100
ARM RAM 0x00000000-0x1c000000 (448 MB), board revision 9000c1, USB powered
Load window open for 3 s (USB console or UART; tools/piload)
Load window closed, nothing received
Loading embedded Mach-O kernel (32828 bytes):
  __TEXT	 0xc0001000 -> phys 0x01001000 (4000 file, 4000 vm)
  __DATA	 0xc0008000 -> phys 0x01008000 (0 file, d000 vm)
  __LINKEDIT 0xc0015000 -> phys 0x01015000 (eac file, 1000 vm)
Handing over to the kernel
Device tree 0x01016000 (3176 bytes), boot_args 0x01017000, top of kernel data 0x01018000
Command line: debug=0x8 serial=3
Entering kernel at 0x01002000

PiZXNU: XNU 1504 ARM kernel, running at virtual 0xc0002124
CPU MIDR 0x410fb767, SCTLR 0x0085187d
USB serial console: waiting for host
boot_args 0xc0017000: revision 1 version 3
  ...
Early boot done; stopping here until osfmk/arm can start Mach.
Heartbeat: ACT LED blinks at 1 Hz; twice a second once a USB host configures us.
Type here: characters echo back.
[usb] port opened on the host
```

PiBoot's whole log now reaches the USB console too: PiBoot runs it during the
load window, disconnects just before entering the kernel, and the kernel
connects again and replays the log. On the host that looks like the port
going away for a moment; `tools/piload` follows it, and PuTTY needs
reopening.

## Reading the ACT LED

| LED | Meaning |
| --- | --- |
| Never lights | The firmware didn't start PiBoot: check the files, the FAT32 format, and that it's a BCM2835 board. |
| A few blinks, then off | The firmware's own error codes; look up the count in the Raspberry Pi documentation's "LED warning flash codes". |
| Fast flicker, 3 s | PiBoot's load window: it is waiting for `tools/piload` (section 2b). |
| Solid on | PiBoot started but the kernel never reached its heartbeat: it stopped in PiBoot, or between the MMU coming on and `arm_init`. The serial log shows which. |
| Fast blink (5 Hz) | PiBoot panicked. The reason is on the serial port and the USB console. `tools/piload` can still reset it from there. |
| Single blink, once a second | The kernel is running at `0xC0000000` with the MMU and caches on. No USB host has set it up (yet). |
| Double blink, once a second | Same, and your computer has configured the USB serial device: the COM port / `ttyACM` exists. |

## What to report back

Whatever the outcome: the board model, the LED behaviour, and the complete
serial output if you have it. Cases that differ from QEMU and are worth
knowing about:

- **Garbled text.** The UART clock isn't the 48 MHz PiBoot assumes. Check that
  `init_uart_clock=48000000` is in `config.txt`.
- **PiBoot's lines are fine, but the kernel's are garbage or missing.** A
  problem with the kernel's early I/O mapping at `0xF0000000` or with cache
  settings, which QEMU doesn't model exactly.
- **USB: the LED never switches to a double blink.** The computer didn't
  enumerate the device. Try another cable (a charge-only cable is the usual
  culprit) and another USB port, avoiding hubs. If you have the GPIO serial
  port, the kernel's `USB serial console:` line says whether the controller
  came up. On Linux, `dmesg` shows how far enumeration got.
- **USB: double blink, but no port or no text.** Enumeration worked but the
  data path didn't; report what the OS shows (Device Manager status, or
  `dmesg` and `lsusb -v -d 1209:0001`).
- **Nothing at all, LED solid.** PiBoot hung before its first print: either
  the PL011 wasn't moved to GPIO 14/15, or the firmware's `device_tree=`
  handling differs.
