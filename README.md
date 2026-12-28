# PiZXNU

A port of XNU (the iOS 4.2.1 generation, xnu-1504) to the Raspberry Pi Zero /
Zero W (BCM2835, ARM1176JZF-S, ARMv6), as the first step toward running
iOS 4.2.1 on the board.

- `xnu/`: Apple's public xnu-1504.15.3 plus the new ARM port
- `boot/`: PiBoot, the iBoot-style loader the Pi firmware starts
- `tools/`: the Mach-O cross toolchain and host tools, built in place
- `docs/PORTING.md`: the plan, the boot chain and the ABI targets

## Getting started

```sh
tools/build-toolchain.sh        # cctools/ld64, MIG, XNU host tools, QEMU, into tools/prefix
make early                      # PiBoot + early ARM kernel
make test                       # boot it headless on QEMU's raspi0 and check the output
make qemu                       # boot it interactively, serial on stdio (Ctrl-A X quits)
make sdcard                     # build/sdcard/: firmware + early kernel for a real Pi Zero

make full                       # full XNU mach_kernel, PiBoot image and HFS+ ramdisk
make test-full                  # boot the full kernel with the ramdisk on QEMU
make test-syscalls              # run a test program as process 1: system calls, fork, exec
make test-sd                    # boot it with the HFS+ image as a raw SD card
make test-sd-mbr                # MBR disk with the HFS+ image in partition 2
make sdcard-full                # full kernel + ramdisk + firmware for a real Pi Zero
```

`make test-full` mounts the ramdisk as `/`, runs the first user thread's
`bsd_ast`/`bsdinit_task`, and reaches `load_init_program`; with the generated
minimal ramdisk it then stops at the expected missing `/sbin/launchd` until
phase 5 adds userland.

`make test-sd` attaches the same HFS+ image as a raw SD card (without an
initrd) and checks that the BCM2835 SDHCI driver recognises it, creates
`/dev/disk0`, mounts it as the root filesystem, and reaches the same launchd
exec attempt.

`make test-sd-mbr` wraps the HFS+ image in an MBR disk with a FAT partition
and an HFS+ partition, boots with no `rd=`, and checks that the driver finds
`disk0s2` through `Content = Apple_HFS` and mounts it. The driver parses
primary MBR partitions (`disk0s1`–`disk0s4`); GPT and extended/logical
partitions are not supported yet.

To build all of it and put it on a microSD card, with iOS from your own copy
(a decrypted system image in `ios-files/img/5.hfsx`):

```sh
tools/install-sd                # erases the card, after asking
tools/install-sd --update       # only a new kernel: apps and data stay
tools/install-sd --grow         # an older card: give apps and data all its room
```

For real hardware, see [docs/REAL_HARDWARE.md](docs/REAL_HARDWARE.md). The
console is available over the Pi Zero's "USB" port (it shows up as a serial
port on your computer) and on the GPIO serial pins.

Once PiBoot is on the SD card, new kernels go over that same USB cable:

```sh
make early && tools/piload      # reset the Pi, send build/mach_kernel.early, show the console
```
