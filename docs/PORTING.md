# PiZXNU porting plan

Goal: run the iOS 4.2.1 kernel interface (XNU 1504.x, Darwin 10.4) on a
Raspberry Pi Zero / Zero W, so that iOS 4.2.1's ARMv6 userland can later run
on top of it.

## Starting point

| What | Status |
| --- | --- |
| iOS 4.2.1 kernel | `xnu-1504.58.28`. Apple never published this source. |
| Base used here | `xnu-1504.15.3` (Mac OS X 10.6.8), the newest public 1504. The Mach, BSD, IOKit and libkern core is the same generation as iOS 4.2.1. |
| ARM code in public 1504 | None. Apple left only build hooks: `ARCH_CONFIGS=ARM`, `ARCH_FLAGS_ARM_<SOC>`, image base `0xC0001000`, default SoC `S5L8900X`. |
| What has to be written | `osfmk/arm`, `osfmk/mach/arm`, `bsd/arm`, `bsd/dev/arm`, `libkern/arm`, `pexpert/arm`, `iokit/IOKit/arm`, the `conf/*.arm` files and `config/*.arm.exports`, and a BCM2835 platform layer. |

Hardware: BCM2835, ARM1176JZF-S (ARMv6K with VFPv2), 512 MB RAM shared with
the VideoCore GPU. That is the same CPU core as the iPhone 3G and iPod touch 2G
(Samsung S5L8900), which iOS 4.2.1 still supported, so its `armv6` binaries
are the ones to target.

## Toolchain

Everything is built into `tools/prefix` by `tools/build-toolchain.sh`. Nothing
is installed system-wide.

- `clang` (system, LLVM 19) with `-target arm-apple-darwin10 -arch armv6`,
  through the `arm-apple-darwin10-clang` wrapper
- cctools-port + ld64 951.9: `as`, `ld`, `otool`, `nm`, `lipo`, `strip`
- MIG from bootstrap_cmds-136
- XNU host tools: `config`, `doconf`, `kextsymboltool`, `setsegname` (from
  xnu-1699's `SETUP`), `unifdef`, `tcsh`; `relpath` and `decomment` live in
  `tools/host-bin`
- `qemu-system-arm` 9.2 with the `raspi0` machine

## Boot chain

```
VideoCore firmware (bootcode.bin, start.elf)
  -> kernel.img = PiBoot, loaded at 0x8000, ARM mode, MMU off
       - UART and early console
       - reads RAM size and the framebuffer from the mailbox
       - opens a 3 s load window: a host can send a kernel (or a new PiBoot)
         over the USB console or the UART instead (tools/piload, loader.c)
       - builds an Apple-style flattened IODeviceTree for the BCM2835
       - copies the Mach-O kernel to its physical load address
       - fills an iOS ARM `boot_args` struct
       - jumps to the kernel entry point: MMU off, r0 = &boot_args (physical)
  -> mach_kernel __start (osfmk/arm/start.s)
       - builds the first-level page table: 0xC0000000 -> physBase
       - turns the MMU on, jumps to the virtual address, calls arm_init(boot_args)
```

PiBoot plays the part iBoot plays on an iPhone, so the kernel side stays
close to what iOS 4.2.1 expects.

`boot_args` (iOS ARM, revision 1, version 3 era):

```c
struct Boot_Video { uint32_t v_baseAddr, v_display, v_rowBytes, v_width, v_height, v_depth; };
typedef struct boot_args {
    uint16_t Revision, Version;
    uint32_t virtBase;          /* 0xC0000000 */
    uint32_t physBase;          /* where the kernel's first page sits in RAM */
    uint32_t memSize;
    uint32_t topOfKernelData;   /* physical end of kernel + device tree + boot_args */
    struct Boot_Video Video;
    uint32_t machineType;
    void    *deviceTreeP;       /* virtual address */
    uint32_t deviceTreeLength;
    char     CommandLine[256];
} boot_args;
```

## User-visible ABI to match iOS 4.2.1 (armv6)

These have to be right before any iOS binary can run. Every item is a working
assumption to check against real iOS 4.2.1 binaries (dyld, libSystem, launchd)
when phase 5 starts.

- System calls: `svc #0x80`; the number goes in `r12` (positive is BSD,
  negative is a Mach trap, `0x80000000` is a machine-dependent call);
  arguments in `r0`-`r6`, more on the stack; the carry flag set means `r0`
  holds an errno.
- Thread pointer: `TPIDRURO` (cp15 c13, c0, 3), which ARM1176 has.
- Commpage at `0xFFFF4000`.
- User address space below `0xC0000000`; the kernel above it.
- 4 KB pages; ARMv6 short descriptors with `XP=1` and ASIDs.
- `arm_thread_state` = r0-r12, sp, lr, pc, cpsr; VFP state = 32 single-precision
  registers + fpscr.
- Mach-O `CPU_TYPE_ARM`, `CPU_SUBTYPE_ARM_V6`.

## Phases

0. **Toolchain.** Done.
1. **Early boot.** Done. PiBoot loader, a minimal `__start`, a UART console,
   tested on QEMU `raspi0` (`make test`) and on a real Pi Zero on 2026-12-18:
   the ACT LED heartbeat confirmed the kernel running at `0xC0000000` with
   the MMU and caches on. Bring-up also has a polled USB serial console
   (CDC-ACM on the OTG port, `pexpert/arm/pe_usbserial.c`), which worked on
   the board the same day. It becomes an IOKit driver later.
2. **Build system.** Make `make TARGET_CONFIGS="development arm bcm2835"` get
   through configuration, header export and MIG; add the `MASTER.arm`,
   `files.arm` and `Makefile.arm` files and the `mach/arm` headers. Then get
   each component compiling one by one, stubbing out the machine-dependent
   functions.
3. **osfmk/arm core.** Exception vectors, the `arm_saved_state` frame,
   context switch, `pmap` for the ARMv6 MMU, locks (`ldrex`/`strex`), the
   BCM2835 interrupt controller and system timer for `rtclock`, `cpu_data`,
   and `machine_routines`. Goal: `kernel_bootstrap` gets as far as starting
   threads.
4. **BSD / IOKit / pexpert.** `bsd/arm` (signals, `sendsig`, `vmparam`),
   `libkern/arm` (atomics, OSByteOrder), the pexpert BCM2835 platform, and an
   IOKit platform expert driven by the device tree. Goal: `bsd_init` mounts
   an HFS+ ramdisk root.
5. **iOS userland.** System call and Mach trap tables to match iOS 4.2.1,
   thread state, the commpage, then running dyld and launchd from an iOS
   4.2.1 `armv6` root filesystem.
6. **Drivers.** SD (SDHOST/EMMC), USB (DWC OTG), framebuffer through the
   mailbox, input. iOS's own drivers (IOMobileFramebuffer, multitouch, and so
   on) need compatible replacements; that is beyond the kernel.
7. **Kernelcache.** Prelinked kexts (`__PRELINK_*`) the way iOS boots, so
   that drivers don't need a separate loader.

## Legal note

The XNU code is APSL 2.0 (see `xnu/APPLE_LICENSE`). This repository holds only
Apple's public source and new code. iOS 4.2.1 userland binaries are
Apple's copyrighted software, and nothing from them is ever committed here.
