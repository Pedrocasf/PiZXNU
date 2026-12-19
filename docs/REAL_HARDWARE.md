# Testing on a real Raspberry Pi Zero / Zero W

This boots the current bring-up kernel (phase 1): PiBoot loads the Mach-O
kernel, the kernel turns the MMU on, prints what it was handed, and then
blinks the green ACT LED forever while serving its consoles. No Mach, BSD or
iOS code runs yet.

**Status:** the 1 Hz heartbeat was verified on a real Pi Zero on 2026-12-18.
Not yet checked on hardware: the serial output against the sample below, and
the USB console (QEMU can't emulate the Pi as a USB device).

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

## 2b. Serial adapter on the GPIO header (alternative)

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
Loading Mach-O kernel (32428 bytes):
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

Over USB, PiBoot's log ends at "Handing over to the kernel"; its last three
lines appear only on the GPIO serial port.

## Reading the ACT LED

| LED | Meaning |
| --- | --- |
| Never lights | The firmware didn't start PiBoot: check the files, the FAT32 format, and that it's a BCM2835 board. |
| A few blinks, then off | The firmware's own error codes; look up the count in the Raspberry Pi documentation's "LED warning flash codes". |
| Solid on | PiBoot started but the kernel never reached its heartbeat: it stopped in PiBoot, or between the MMU coming on and `arm_init`. The serial log shows which. |
| Fast blink (5 Hz) | PiBoot panicked. The reason is on the serial port, and on the USB console, which PiBoot starts when it panics. |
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
