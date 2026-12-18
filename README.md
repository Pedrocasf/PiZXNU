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
make qemu                       # boot it on QEMU's raspi0, serial on stdio
```

On real hardware, copy `build/kernel.img` to the SD card's boot partition next
to the Pi firmware, along with `boot/config.txt`.
