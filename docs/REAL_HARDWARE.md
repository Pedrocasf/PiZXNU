# Testing on a real Raspberry Pi Zero / Zero W

This boots the current bring-up kernel (phase 1): PiBoot loads the Mach-O
kernel, the kernel turns the MMU on, prints what it was handed, and then
blinks the green ACT LED forever. No Mach, BSD or iOS code runs yet.

**Status:** verified on a real Pi Zero on 2026-12-18 (1 Hz heartbeat). The
serial output on real hardware hasn't been checked against the sample below.

## What you need

- A Pi Zero, Zero W, or Zero WH (BCM2835). **Not** a Zero 2 W.
- A microSD card. Any size; only a small FAT32 partition is used, and it is
  erased.
- Optional, but needed to see any text: a **3.3 V** USB-to-serial adapter
  (FTDI, CP2102, CH340, ...). A 5 V adapter can damage the Pi.

Without a serial adapter you can still tell how far it got from the LED.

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

## 2. Wire the serial adapter (optional)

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

Start the terminal first, then power the Pi. You should see roughly this
(this is QEMU's output with a real board's revision code filled in. The board
revision is `900092` or `900093` for a Zero and `9000c1` for a Zero W; the
SCTLR value may differ slightly, since the firmware sets some bits differently
from QEMU):

```
PiBoot for PiZXNU (BCM2835), machine c42, atags 0x00000100
ARM RAM 0x00000000-0x1c000000 (448 MB), board revision 9000c1
Loading Mach-O kernel (14516 bytes):
  __TEXT	 0xc0001000 -> phys 0x01001000 (2000 file, 2000 vm)
  __DATA	 0xc0004000 -> phys 0x01004000 (0 file, 9000 vm)
  __LINKEDIT 0xc000d000 -> phys 0x0100d000 (8b4 file, 1000 vm)
Device tree 0x0100e000 (2752 bytes), boot_args 0x0100f000, top of kernel data 0x01010000
Command line: debug=0x8 serial=3
Entering kernel at 0x01002000

PiZXNU: XNU 1504 ARM kernel, running at virtual 0xc0002124
CPU MIDR 0x410fb767, SCTLR 0x0085187d
boot_args 0xc000f000: revision 1 version 3
  virtBase 0xc0000000 physBase 0x01000000 memSize 0x1b000000 (432 MB)
  ...
Device tree at 0xc000e000, 2752 bytes:
  device-tree (RaspberryPi,Zero)
    ...
Early boot done; stopping here until osfmk/arm can start Mach.
Heartbeat: ACT LED blinks at 1 Hz.
```

## Reading the ACT LED

| LED | Meaning |
| --- | --- |
| Never lights | The firmware didn't start PiBoot: check the files, the FAT32 format, and that it's a BCM2835 board. |
| A few blinks, then off | The firmware's own error codes; look up the count in the Raspberry Pi documentation's "LED warning flash codes". |
| Solid on | PiBoot started but the kernel never reached its heartbeat: it stopped in PiBoot, or between the MMU coming on and `arm_init`. The serial log shows which. |
| Fast blink (5 Hz) | PiBoot panicked; the reason is on the serial port. |
| Slow blink (1 Hz) | Success: the kernel is running at `0xC0000000` with the MMU and caches on. |

## What to report back

Whatever the outcome: the board model, the LED behaviour, and the complete
serial output if you have it. Cases that differ from QEMU and are worth
knowing about:

- **Garbled text.** The UART clock isn't the 48 MHz PiBoot assumes. Check that
  `init_uart_clock=48000000` is in `config.txt`.
- **PiBoot's lines are fine, but the kernel's are garbage or missing.** A
  problem with the kernel's early I/O mapping at `0xF0000000` or with cache
  settings, which QEMU doesn't model exactly.
- **Nothing at all, LED solid.** PiBoot hung before its first print: either
  the PL011 wasn't moved to GPIO 14/15, or the firmware's `device_tree=`
  handling differs.
