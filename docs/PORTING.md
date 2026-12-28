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

   **Status (2026-12-18): configuration and header export work.**
   `tools/xnu-make exporthdrs` finishes cleanly, and in `tools/xnu-make -k`
   `doconf`/`config` generate a Makefile for all seven components. Then the
   machine-independent sources compile until they reach an `osfmk/arm`
   header phase 3 hasn't written yet. What made that possible:
   - `makedefs/MakeInc.def`:
     - `DEFAULT_ARM_MACHINE_CONFIG = BCM2835`.
     - `ARCH_FLAGS_ARM_BCM2835 = -arch armv6`, `MACHINE_FLAGS_BCM2835 = -DBCM2835`.
     - ARMv6 builds as ARM, not Thumb (`-mno-thumb`).
     - C++ builds as `-std=gnu++98`.
     - `MAKEJOBS` uses `nproc` where there is no `/usr/sbin/sysctl`.
     - A short list of diagnostics that newer clang added stays warnings
       (`-Wno-error=…`), not errors.
     - The object dir `DEVELOPMENT_ARM` next to `DEVELOPMENT_ARM_BCM2835`
       is upstream behaviour: the machine-independent header stage leaves
       out the machine config.
   - `{osfmk,bsd,iokit,libkern,libsa,pexpert,security}/conf/{MASTER,files,Makefile}.arm`:
     - The i386 configurations, with `intel` → `arm`.
     - DTrace and the x86-only options are dropped.
     - No `-Werror` in the `.arm` fragments during bring-up.
   - `doconf.csh` (all seven copies):
     - Runs through `env -S csh -f`.
     - Takes `config` from `PATH`.
     - `tools/host-bin/vers_string` stands in for Apple's tool.
   - `config/*.arm.exports`: the i386 symbol lists with the x86-only
     symbols filtered out.
   - `__arm__` branches in every `<machine/…>` dispatch header and in
     `sys/cdefs.h`, `sys/fasttrap_impl.h` and `profiling/machine`.
   - 4903-only includes taken out of the copied ARM headers.
     `bsd/arm/types.h` is now the 1504 i386 file, since 1504's
     machine-independent code expects a 64-bit `user_addr_t`.
   - New small `osfmk/arm` headers: `arch.h`, `setjmp.h`, `machlimits.h`,
     `machparam.h`, `vm_tuning.h`, `xpr.h`. Also `libsa/arm/types.h` and
     `profiling/arm/profile-md.h`.

   Where each component first stops (`JOBS=1 tools/xnu-make -k`):

   | component | objects built | first error |
   |---|---|---|
   | osfmk | 17 / 143 | `machine/simple_lock.h`: no `arm/simple_lock.h` |
   | bsd | 29 / 270 | `machine/locks.h`: no `arm/locks.h` |
   | iokit | 3 / 53 | `machine/locks.h`: no `arm/locks.h` |
   | libkern | 19 / 43 (+ kmod libs) | `machine/locks.h`: no `arm/locks.h` |
   | libsa | 0 / 1 | `machine/locks.h`: no `arm/locks.h` |
   | pexpert | 3 / 6 (all of `pexpert/arm`) | `machine/io_map_entries.h`: no `arm/io_map_entries.h` |
   | security | 0 / 19 | `machine/locks.h`: no `arm/locks.h` |

   Missing headers, by number of failed includes: `locks.h` 332,
   `simple_lock.h` 109, `machine_routines.h` 8, `cpu_number.h` 5, `task.h` 3,
   `io_map_entries.h` 3, `cpu_data.h`, `thread.h`, `cpu_capabilities.h` 1
   each. Writing `locks.h` and `simple_lock.h` will unblock most files and
   show the next layer.

   `osfmk/arm/start.s` also waits on phase 3. Every `.s` depends on
   `assym.s`, and `assym.s` is generated from `osfmk/arm/genassym.c`, which
   doesn't exist yet. `osfmk/arm/arm_init.c` and the `pexpert/arm` files do
   build under XNU's own build.

   Still to come:
   - The other dispatch headers whose `arm/` target doesn't exist yet:
     `ast.h`, `ast_types.h`, `commpage.h`, `cpu_affinity.h`, `db_machdep.h`,
     `machine_cpu.h`, `machine_rpc.h`, `pmap.h`, `sched_param.h`, `timer.h`,
     `trap.h`, `chud`, `dis_tables.h`. All of them are phase 3 or 4.
   - `libsyscall` and the user-only headers (`mach/vm_page_size.h`,
     `System/arm/cpu_capabilities.h`) wait for phase 5.
3. **osfmk/arm core.** Exception vectors, the `arm_saved_state` frame,
   context switch, `pmap` for the ARMv6 MMU, locks (`ldrex`/`strex`), the
   BCM2835 interrupt controller and system timer for `rtclock`, `cpu_data`,
   and `machine_routines`. Goal: `kernel_bootstrap` gets as far as starting
   threads.

   **Status (2026-12-19): the machine-dependent headers are in; the build
   now stops at specific ARM pieces still to write.** 1504 still contains
   the 32-bit PowerPC port, and its headers describe exactly the interface
   1504's shared code expects, so `osfmk/arm` follows them:
   - From `osfmk/ppc`, renamed: `locks.h`, `simple_lock.h`
     (`usimple_lock()` stays a function, no PowerPC fast path),
     `hw_lock_types.h`, `lock.h`, `io_map_entries.h`, `cpu_number.h`,
     `task.h`, `ast_types.h`, `machine_cpu.h`, `machine_rpc.h`,
     `cpu_affinity.h`; `machine_routines.h` without PowerPC's power and
     clock-tuning calls.
   - Written for ARM:
     - `thread.h`: `struct arm_saved_state` in `arm_thread_state` order
       (r0-r12, sp, lr, pc, cpsr, then far/fsr/exception), VFPv2 state, the
       kernel context (r4-r11, sp, lr) at the top of each kernel stack
       (`STACK_IKS`), and `machine.cthread_self` as Apple's own `__arm__`
       branches in `kern/thread.c` and `kern/bsd_kern.c` expect.
     - `cpu_data.h`: `current_thread()` in TPIDRPRW, which leaves TPIDRURO
       for the user thread pointer.
     - `pmap.h`: TTBCR.N = 1, so each user pmap has an 8 KB L1 for 0-2 GB
       and the kernel's 16 KB L1 covers 2-4 GB; nG user mappings with 8-bit
       ASIDs; 1 KB coarse L2 tables.
     - `cpu_capabilities.h`: commpage at 0x40000000, as on iOS 4.2.1, with
       the field offsets of later ARM xnu (which moved it to 0xFFFF4000).
     - `ast.h`, `sched_param.h`: empty.
   - `mach/arm/thread_status.h`: xnu-4903's kernel-private (mostly arm64)
     saved-state block removed; the public iOS thread states stay.
   - Shared code: an ARM `OSBacktrace` (r7 frame chain); `libsa` skips the
     prelinked-kext remap on ARM, as Apple's own `__arm__` guard there
     intended; `vm_fault.c` and `vm_resident.c` no longer include PowerPC
     headers unconditionally; `makesyscalls.sh` no longer relies on BSD
     awk dropping `\(` (Debian's mawk keeps it).
   - `makedefs`: `-Wcast-align`, `-Wcast-qual`, `-Wmismatched-tags`,
     `-Wprivate-extern`, `-Wunused-parameter` and a few other newer-clang
     diagnostics are warnings, not errors. `-Wcast-align` stays visible
     because unaligned `ldrd`/`ldm` fault on ARMv6.

   **Status (2026-12-19, later): everything compiles; the build stops at
   the `mach_kernel` link.** All seven components compile completely (osfmk
   143 objects, bsd 270, iokit 53, libkern 43, libsa 1, pexpert 6,
   security 19), `osfmk/arm/genassym.c` generates `assym.s`, and `start.s`
   builds under XNU's own rules. What cleared the last errors:
   - More `osfmk/arm` headers: `commpage/commpage.h`, `trap.h` (exception
     numbers, CHUD hooks), `db_machdep.h` (MACH_KDB unsupported),
     `chud/arm/chud_xnu_private.h`, `genassym.c`. `genassym.c` uses `%c0`
     and starts each marker line with `@ `: clang prints immediates with
     `#` and turns a leading `#` into ARM's `@` comment.
   - `__arm__` branches in shared code: core-dump thread flavors
     (`kern_core.c`), `bkpt` as `TRAP_DEBUGGER` (`kdebug.c`), `ARCHNAME
     "arm"` (`OSKext.cpp`), last physical page from `avail_end`
     (`iokit_rpc.c`), a direct call instead of an IPI on the single core
     (`pmc.c`), and pthread/workqueue thread start-up (`pthread_synch.c`:
     arguments in r0-r5 as later ARM xnu does, stack hint 0x2FE00000 below
     iOS's shared cache at 0x30000000; both to check against iOS 4.2.1 in
     phase 5).
   - System calls: 1504's `makesyscalls.sh` has an `__arm__` path without
     argument munging. That cannot work here: `user_addr_t` is 64 bits wide
     in this kernel, so the argument structs do not match the user's words.
     It is removed; ARM uses mungers (`bsd/dev/arm/munge.c`), as Intel does.
   - `mach/arm/vm_types.h`: `vm_map_*` and `mach_vm_*` are 64-bit inside
     the kernel, as on 1504's 32-bit i386 kernel, because 1504's shared code
     assumes so. **Phase 5:** the iOS SDK makes `mach_vm_address_t` 32-bit
     in user space before iOS 5.0, so the MIG wire types for `mach_vm_*`
     must match iOS 4.2.1.
   - Newer clang: the variable-length-array unions in `kern_malloc.c` and
     `audit_bsd.c` compute the same size directly; an unused second
     flexible array in `IOMemoryDescriptor.cpp` is gone; a null test of an
     array in `OSRuntime.cpp` is dropped.
   - Assembly says `.code 32`, not `.arm`: XNU's build defines `arm` as a
     macro (`-Darm`, like `-Di386`).
   - The commpage: 1504 maps it through each task's `vm_map`, as on
     i386/PowerPC. That works unchanged at iOS 4.2.1's address, 0x40000000.

   **The link needed 364 machine-dependent symbols**, which are the
   implementation work of phases 3 and 4 (`tools/xnu-make -k` leaves the
   list in `build/xnu-undefined.txt`). **All of them are now resolved and
   the full `mach_kernel` links**; the groups are kept here for the record:

   | group | symbols | for example |
   |---|---|---|
   | locks | ~~49~~ done | `lck_mtx_*`, `lck_rw_*`, `lck_spin_*`, `usimple_lock*`, `hw_lock_*` |
   | pmap and physical memory | ~~54~~ done | `pmap_enter`, `pmap_create`, `pmap_switch`, `kvtophys`, `mem_size` |
   | CPU, interrupts | ~~51~~ done | `ml_set_interrupts_enabled`, `current_thread`, `cpu_number`, `machine_idle`, `halt_all_cpus` |
   | time | ~~19~~ done | `mach_absolute_time`, `rtclock_init`, `timer_update`, `clock_get_system_nanotime` |
   | compiler runtime | ~~9~~ done | `__udivsi3`, `__divdi3`, `__cxa_atexit` (ARMv6 has no divide instruction) |
   | copy, string | ~~11~~ done | `bcopy`, `memcpy`, `memset`, `strlen`, `_OSSwapInt16/32` |
   | threads, context switch and exceptions | ~~36~~ done | `machine_switch_context`, `machine_thread_create`, `call_continuation`, `thread_exception_return`, `sleh_*` |
   | copyin/copyout | ~~8~~ done | `copyin`, `copyout`, `copystr`, `copywithin` (direct for now; fault fixups later) |
   | debugger (kdp) | ~~24~~ done | `kdp_machine_*`, `Debugger` |
   | console and platform expert | ~~26~~ done | `PE_init_iokit`, `PE_boot_args`, `cnputc`, `kprintf`, `vc_*` |
   | BSD machine-dependent | ~~17~~ done | `unix_syscall_return`, `sendsig`, `sigreturn`, `cdevsw`, `grade_binary` |
   | commpage | ~~2~~ done | `commpage_populate`, `commpage_set_timestamp` |

   **Status (2026-12-19, later): the CPU, clock and run-time pieces are
   in; 211 undefined symbols became 114.** What went in:
   - `osfmk/arm/compiler_rt.c`: `/` and `%` for 32- and 64-bit integers
     without a divide instruction (shift-subtract), signed wrappers, and
     `__cxa_atexit`. ARMv6 has no hardware divide, and the kernel is
     freestanding, so clang's calls had nowhere to go.
   - `osfmk/arm/string.c`: `memcpy`, `memmove`, `memset`, `memcmp`, `bcmp`,
     `bcopy`, `ovbcopy`, `bzero`, `strlen`, and external `_OSSwapInt16/32`.
     Byte loops for now: ARMv6 faults on unaligned LDM/STRD.
   - `osfmk/arm/bcm2835_timer.c`: the 1 MHz system timer's 64-bit CLO/CHI
     counter, compare registers, and the ARM interrupt controller's
     enable/disable/pending registers. `timer_test.c` checks compare 1 and
     GPU IRQ 1 from the early kernel (17 checks on QEMU).
   - `osfmk/arm/cpu.c` and `cpu_data_internal.h`: `cpu_data_master` for the
     single core, CPU type/subtype (ARM/V6), processor mapping,
     `cpu_info`/`cpu_control`, and the out-of-line `current_thread()` that
     bsd/iokit (which do not see the inline) link against.
   - `osfmk/arm/machine_routines.c`: CPSR interrupt state, `ast_pending`,
     AST cause hooks, `machine_idle` (WFI with IRQs enabled), CPU count
     and info, `ml_stack_remaining`, `halt_all_cpus`, and small glue
     (`consider_machine_*`, `coredumpok`, `pmsControl` stub as the BCM2835
     has no power stepping, `perfASTHook`, `debug_task`).
   - `osfmk/arm/rtclock.c`, `etimer.c`, `conf.c`: absolute time is the
     system timer's microseconds (timebase 1000/1), compare 1 is the event
     timer interrupt, `setPop()` arms it, `timer_grab`/`timer_update` keep
     the 32-bit hi/lo kernel timers coherent, and `gPEClockFrequencyInfo`
     gives the sysctls plausible BCM2835 values. `rtclock_config()`
     enables GPU IRQ 1 and calls `clock_timebase_init()`.
   - Shared build fixes: bsd's `MASTER.arm` enables `config_fse` (the
     security component already had `CONFIG_FSE=1`, so its `add_fsevent()`
     calls had no definition), `vm_apple_protect.c` is in `files.arm`,
     `mach_msg_destroy_from_kernel()` exists for the newer MIG's reply
     error path, and `etext`/`sectPRELINKB`/`sectSizePRELINK` are filled
     from the Mach-O header in `arm_vm_init()`.
   - Note for reconfiguring: the bundled `config(8)` segfaults when it
     rewrites an existing option header whose value changed (for example
     `config_fse.h` going 0 to 1). Delete that generated header
     (`build/xnu/obj/*/.../config_<option>.h`) before rebuilding; a fresh
     build never hits it.

   **Status (2026-12-19, later still): exceptions and threads are in;
   114 undefined symbols became 77.** What went in:
   - `osfmk/arm/vectors.s`: the one-page high-vector table (mapped at
     0xFFFF0000 by `arm_exception_init()`), the exception prologues and the
     full save/restore. Every vector stores lr/SPSR on the SVC stack with
     `srsdb`, switches to SVC and decides from the saved CPSR whether the
     interrupted context was user or kernel. User exceptions save r0-r12,
     user sp/lr, pc and cpsr into `machine.uss` (`machine.upcb`) and run
     the handler on a fresh kernel stack; kernel exceptions build an
     `arm_saved_state` on the interrupted kernel stack and restore the
     whole kernel state. lr is adjusted for IRQ (-4), prefetch abort (-4)
     and data abort (-8), so the saved pc is the faulting instruction and
     a handled fault retries.
   - `osfmk/arm/cswitch.s`: `machine_switch_context` (saves r4-r11/sp/lr
     at `machine.kstackptr` unless a continuation is supplied, loads the
     new thread's state, sets current_thread and TPIDRURO),
     `machine_load_context`, `call_continuation`, and the user-return tail
     used by `thread_exception_return` / `thread_bootstrap_return`.
   - `osfmk/arm/trap.c`: `arm_dispatch_exception` calling the
     `sleh_undef`/`sleh_swi`/`sleh_abort`/`sleh_irq` hooks from trap.h;
     the abort handler reads DFSR/DFAR (or IFSR/IFAR), applies
     `arm_fast_fault()` and `vm_fault()`; the IRQ handler acknowledges the
     BCM2835 system-timer interrupt through rtclock_intr(). ASTs are taken
     on the way out (`arm_exception_check_ast`), which is the kernel
     preemption point. `thread_syscall_return` stores r0 and returns.
     (Before phase 5) SWI and undefined instructions panicked until the syscall and VFP
     work.
   - `osfmk/arm/pcb.c`: machine_thread_create/destroy/state get/set for
     ARM_THREAD_STATE, ARM_VFP_STATE and ARM_EXCEPTION_STATE,
     `_MachineStateCount`, kernel stack attach/detach/handoff,
     machine_switch_context/load_context wrappers that also switch pmap,
     `act_thread_csave`/`catt`, the BSD thread helpers (entry point,
     user stack, fork return registers, cthread self, wq state) and the
     machine_task/inherit hooks.
   - Object-name note: the vector file is `vectors.s`, not `exception.s`,
     because `osfmk/kern/exception.c` already produces `exception.o`.

   **System calls (phase 5, started 2026-12-25).** `make test-syscalls` boots
   `user/systest.c`, a static armv6 program, as `/sbin/launchd`: 117 checks of
   BSD calls, Mach traps, fork, vfork, exec, pipes, mmap, compressed files, faults, VFP,
   signal handlers, the commpage, the display, the touch panel, sound, the battery, the clock and the network. All
   passed on a real Pi Zero v1.3 the same day. To test touch there, send
   `tap 80 120` while it waits for one; without it that check is left out. The test leaves a pattern on the screen: red,
   green, blue and white bars, dark on the left, in a white frame. In QEMU
   every pixel of it is compared. It also plays four rising notes over HDMI.
   - `sleh_swi()` sends r12 > 0 and 0 (indirect) to `unix_syscall()`
     (`bsd/dev/arm/systemcalls.c`), negative numbers to `mach_call_munger()`
     and 0x80000000 to `machdep_call()` (both `osfmk/arm/bsd_arm.c`). Words
     past r0-r6 are read from sp + 28 for BSD calls; Mach traps use r8.
   - Trap -3 is `mach_absolute_time()`. That, the cache calls, fork's r1
     and the signal trampoline match the libSystem of iOS 4.2.1 (8C148,
     armv6), read from the user's own copy. No Apple file is in this repo.
   - Faults in user programs raise Mach exceptions and become signals.
   - `SCTLR.U` is now set. Without it a real ARM1176 silently rotates
     unaligned loads, which QEMU does not show; HFS+ failed to mount.
   - VFP (`osfmk/arm/vfp.c`): registers are loaded at a thread's first VFP
     instruction and saved at the next switch. FPSCR starts in RunFast mode.
   - Signal handlers: `sendsig()`/`sigreturn()` with the ucontext and mcontext
     of the iOS SDK.
   - Commpage (`osfmk/arm/commpage/commpage.c`): data only, mapped read-only at
     0x40000000. iOS 4.2.1's dyld and libSystem read just the capabilities
     (+0x20), memory pressure (+0x30) and time of day (+0x40).
   - The event timer (`setPop()`) could miss a deadline: the BCM2835 timer
     fires only when the counter equals the compare value. It now checks after
     writing it. Under QEMU about half the runs lost a timer before that.
   - Not done: dyld and the 32-bit MIG types mentioned above.

   **Thread review and self-test (2026-12-25).** `make test-threads` boots
   the full kernel with `threadtest=1`, which runs `osfmk/arm/thread_test.c`
   just before `bsd_init()`: 22 checks of blocking switches, continuations
   and stack handoff, kernel preemption, and ARM and Thumb code running in
   user mode in two tasks. An ordinary boot has no launchd, so it never
   entered user mode. Fixed along the way:
   - Prefetch aborts read the watchpoint FAR (c6,c0,1) as the fault address;
     the first user instruction would have panicked. The saved pc is used.
   - `thread_set_state()` stored any CPSR, so user code could ask to return
     in SVC mode. Only the flags and Thumb bit are taken now.
   - An interrupt in kernel mode did not take an urgent AST, so a busy kernel
     thread could not be preempted.
   - Alignment and external aborts were retried forever when `vm_fault()`
     found the page present; they now reach the panic.
   - Aborts ran `vm_fault()` with interrupts off, and a kernel-mode fault on
     a user address (copyin/copyout) looked in `kernel_map`.
   - Exception returns do CLREX. The test does not isolate this one: other
     atomics in the interrupt path hide its absence.
   - `machine_idle()` could sleep through an interrupt taken just before
     WFI; an AST could be missed on the way to user mode; workqueue and
     pthread entry points in Thumb state were started in ARM state.
   Not done: VFP registers are not switched (user VFP instructions panic),
   and `svc` and unresolved user faults panic until phase 5.

   **Status (2026-12-19, kernel link): the full `mach_kernel` links and boots to
   BSD init.** All 364 machine-dependent symbols are resolved;
   `tools/xnu-make` produces `build/xnu/obj/DEVELOPMENT_ARM_BCM2835/mach_kernel`
   (armv6, 4.5 MB), `make full` embeds it in PiBoot as
   `build/kernel.full.img`, and `make test-full` boots it on QEMU and checks
   that it reaches Mach threads and BSD init. The QEMU boot milestones are:
   - `arm_init()` runs the real start-up order: `cpu_bootstrap()`,
     `PE_init_platform(FALSE)`, `printf_init()`/`panic_init()`,
     `thread_bootstrap()`, `processor_bootstrap()`, `cpu_init()`,
     `arm_vm_init()`, `arm_exception_init()`, `PE_create_console()` and
     `machine_startup()` -> `kernel_bootstrap()`. `kernel_bootstrap()` runs
     `vm_mem_bootstrap()`, `sched_init`, `ipc_bootstrap`, `machine_init`,
     `clock_init`, `task_init`, `thread_init`, creates the kernel bootstrap
     thread and switches to it through `load_context()`. That is the first
     real ARM context switch and the first kernel thread
     (`kernel_bootstrap_thread`) starts and runs its whole sequence.
   - `PE_init_iokit()` now calls `StartIOKit()`. `IOLibInit()` and
     `OSlibkernInit()` run the kernel's C++ constructors, the KLDBootstrap
     constructor initializes `OSKext`, and IOKit creates the platform root.
     `bsd_init()` starts (booter memory-map message, BSD copyright, MAC
     framework, buffer headers).
   - At this point it stopped in `IOPanicPlatform::start`:
     `Unable to find driver for this platform: "RaspberryPi,Zero".`
     The BCM2835 platform expert (with its CPU, interrupt-controller, timer
     and device-tree binding) was the next piece; see the phase 4 status
     below. The kernel is a working
     multiprocessing (single-core) Mach with a working VM, scheduler,
     exception handlers, timer and IOKit runtime underneath that.
   What went in for the link and the boot:
   - `pexpert/arm/pe_bootargs.c`, `pe_kprintf.c`, `pe_init.c`,
     `pe_stubs.c`: `PE_state`, `PE_boot_args`, `kprintf`/`PE_init_kprintf`
     (serial + USB console), `PE_init_platform`, the console hooks,
     `PE_init_iokit -> StartIOKit`, the timebase callback, and stubs for the
     video console and panic dialog.
   - `osfmk/arm/kdp_machdep.c`: `Debugger()` and the KDP machine hooks. KDP
     register/memory/debug support is not real yet; `Debugger()` prints and
     returns so `panic()` reaches its halt loop.
   - `bsd/dev/arm`: `conf.c` (cdevsw major 0 console and major 12 km; no
     block devices yet), `cons.c`, `km.c` (from PowerPC), `kern_machdep.c`
     (`grade_binary` accepts only armv6), `stubs.c` (direct copyin/copyout,
     no fault fixups yet), `systemcalls.c` (`unix_syscall_return`) and
     `unix_signal.c` (`machine_exception`; `sendsig` panics and `sigreturn`
     returns EINVAL until phase 5).
   - `osfmk/arm/commpage/commpage.c`: the commpage functions were stubs until
     phase 5.
   - `osfmk/arm/arm_init.c`: the full start-up path above;
     `machine_routines.c`: `machine_conf()`/`machine_startup()`; `pcb.c`:
     `machine_set_current_thread()` points `init_thread` at
     `cpu_data_master`.
   - `vm_init.c`/`startup.c`: the `*_kprintf` step traces are enabled while
     the port is being brought up; `trap.c` prints the faulting PC, LR, SP
     and a frame-pointer backtrace for kernel aborts. `make test` still passes
     (atomics 23, mmu 24, crt/string 51, timer/irq 17, piload).
   Problems found and fixed while booting:
   - The ARM C++ pointer-to-member-function is two words: word 0 is the
     function address (non-virtual) or vtable byte offset (virtual), and bit 0
     of word 1 marks "virtual". That is neither the GCC 2.95 kext layout nor
     the Itanium `+1` scheme the generic `_ptmf2ptf` uses. Added an ARM branch
     to `OSMetaClass.h`; without it `IOWorkLoop::_maintRequest` was passed to
     `IOCommandGate` as its small vtable offset (0x8C) and called as an
     address.
   - The user L1 table and `pmap_tt_object` are now made when the first user
     pmap is created, not in `pmap_init()`. `pmap_init()` runs before
     `zone_init()`, and `task_init()` creates (and immediately discards) a
     user map before any task exists; the old order reached
     `kmem_alloc_contig() -> vm_map_wire() -> vm_fault_enter()` with
     `current_task()` NULL.
   - `vm_map_offset_t` is 64-bit in the kernel. After that change the build
     did not rebuild all users (an old `vm_resident.o` had 32-bit argument
     layout, so `pmap_enter` saw shifted arguments). A clean rebuild of
     `build/xnu` fixed it; assume header changes may need `rm -rf build/xnu`.
   - PiBoot's device tree now carries `interrupt-controller`, `#interrupt-cells`,
     `AAPL,phandle` and per-device `interrupt-parent`. Without them IOKit's
     `IODTMapOneInterrupt` either looped forever or dereferenced a null
     interrupt parent.
   - `xnu/config/Makefile` now refers to the source export lists through
     `$(SRCROOT)/config`. Symbolset generation still reports 42 names from
     the Intel/PPC/Apple lists that do not exist in the ARM kernel (mostly
     unsupported machine functions and C1 complete-object constructor
     aliases). `mach_kernel` is produced and boots; the symbol sets are not
     needed for this stage.
   **Locks (done).** `osfmk/arm/atomic.c` has the atomics (`hw_atomic_*`,
   `hw_compare_and_store`, `OSCompareAndSwap`, with LDREX/STREX; the
   64-bit ones with interrupts off, since plain ARMv6 lacks LDREXD), the
   bit arrays (`setbit`, `ffsbit`, ...) and `hw_lock_*`. The early kernel
   links it with `atomic_test.c`, and `make test` checks its 23 checks on
   QEMU. `osfmk/arm/locks_arm.c` has the rest:
   - preemption: a per-thread count, as on PowerPC; going back to 0 with
     interrupts on takes an urgent AST (`ast_taken`).
   - `usimple_lock` and `lck_spin`: `hw_lock` on the interlock word.
   - `lck_mtx`: PowerPC's layout (owner | wait | interlock), a
     compare-and-swap fast path, and the shared `lck_mtx_lock_wait` /
     `lck_mtx_unlock_wakeup` for blocking and priority promotion.
   - `lck_rw` and `lock_t`: the classic Mach algorithm under the interlock
     bit, writers first by default; no spinning before sleeping, since on
     one core the holder can't run while we spin.
   - On one core a held spin lock means deadlock, so `hw_lock_to`'s
     timeout counts spin iterations and only bounds how long it takes to
     report the failure.
   - Not implemented: `LCK_ATTR_DEBUG` (indirect locks with statistics);
     every lock is direct. Machine start-up must set the current thread
     (TPIDRPRW) before the first lock.
   Mutex and rw-lock paths that block can't be tested until threads run.

   **pmap (done).** `osfmk/arm/pmap.c`, with CP15 helpers in `proc_reg.h`
   and cache maintenance in `caches.c`:
   - Layout: user space 0-2 GB through TTBR0 (TTBCR.N = 1, an 8 KB table
     per pmap, non-global entries with 8-bit ASIDs); the kernel through
     TTBR1, which is start.s's boot table. All of RAM stays mapped at
     0xC0000000 with 1 MB sections (the "RAM window"), so `phystokv()`
     reaches every page and page tables need no mappings of their own.
     kernel_map is the space from the end of the window to the early I/O
     window at 0xF0000000 (about 336 MB with 432 MB of RAM); its coarse
     tables are allocated at boot. The top megabyte holds the high vectors
     (`pmap_map_high_page`).
   - Coarse tables come four to a page, one page per aligned 4 MB group.
     Nesting (the shared region) shares a group's tables, so it works in
     4 MB units (`pmap_nesting_size_min`).
   - Reference/modify are emulated for user mappings: not referenced means
     no access, writable but not modified means read-only, and the abort
     handler is to call `arm_fast_fault()` before `vm_fault()`. Kernel and
     wired mappings are not emulated.
   - pv entries for kernel mappings are static (one per kernel_map page), so
     kernel `pmap_enter()` never allocates; user ones come from a zone.
   - ASIDs: 255, with a generation counter; when they run out the TLB is
     flushed and pmaps get new ones as they next run.
   - `arm_vm_init(boot_args *)` sets it all up; machine start-up must call
     it with a current thread set (the pmap lock needs one).
   - The early kernel's `mmu_test.c` checks on QEMU what this relies on: the
     TTBCR split, every access-permission encoding for privileged and user
     accesses (LDRT/STRT), the no-access and read-only states of the
     emulation, ASIDs across `pmap_switch`'s sequence, the all-fault TTBR0
     table, and high vectors. It found that TTBCR must split before TTBR0
     changes, or TTBR0 briefly translates the kernel. QEMU doesn't enforce
     XN before ARMv7, so XN is reported ("XN enforced" on real hardware)
     rather than required.

4. **BSD / IOKit / pexpert.** `bsd/arm` (signals, `sendsig`, `vmparam`),
   `libkern/arm` (atomics, OSByteOrder), the pexpert BCM2835 platform, and an
   IOKit platform expert driven by the device tree. Goal: `bsd_init` mounts
   an HFS+ ramdisk root.

   **Status (2026-12-19, later): the platform expert starts and `bsd_init`
   reaches the root-device wait.**
   - `BCM2835PlatformExpert` (`iokit/Drivers/platform/drvBCM2835PlatformExpert`,
     a subclass of `IODTPlatformExpert`) matches the `RaspberryPi,Zero` root
     through a new `gIOKernelConfigTables` personality, so
     `IOPanicPlatform` no longer matches. `IODTPlatformExpert` publishes the
     device tree. `start()` also publishes the `IORTC` resource, so
     `IOKitInitializeTime()` does not spend 30 seconds waiting for an RTC
     that does not exist.
   - `bsd/dev/arm/conf.c` now has 64 cdevsw/bdevsw majors and a matching
     `chrtoblktab`. With only 16 majors, `ptmx_init()` and `bpf_init()`
     could not allocate majors; `loopattach()` then called `bpfattach()`
     with a NULL lock and faulted.
   - Exception exits now take ASTs only when the exception came from user
     mode. Taking `AST_ALL` on a kernel-mode exception can block with
     `thread_exception_return` as the continuation; on a kernel thread that
     has no user state this appeared as a "user" prefetch abort at pc 0.
     `_arm_return_to_user` now checks `machine.upcb` and panics with a
     backtrace if a kernel thread ever takes that path.
   - The boot now gets through `bsd_bufferinit` (2211 buffer headers),
     `mbinit` (27 MB), `bsd_autoconf`/`kminit`, `ptmx_init`, `bpf_init` and
     `loopattach`. It then stops in `IOFindBSDRoot` waiting for an `IOMedia`
     service with `Content = Apple_HFS`. The next pieces are a block-storage
     or `IOMedia` provider plus an HFS+ root image. `IOFindBSDRoot` already
     knows the `rd=mdX` path through a `/chosen/memory-map` `RAMDisk`
     property, so a PiBoot-provided ramdisk is the shortest route to a
     mounted root. The platform expert still needs real CPU,
     interrupt-controller and timer provider classes, and phase 5's syscall
     and commpage work is still outstanding.
   - `make test-full` now also checks
     `bsd_autoconf: calling kminit`; `make test` remains green (atomics 23,
     mmu 24, crt/string 51, timer/irq 17, piload).

   **Status (2026-12-19, RAMdisk): the HFS+ ramdisk root mounts and the init
   exec path runs.**
   - PiBoot parses ATAG_INITRD2, validates the range, copies the image after
     the kernel, passes `/chosen/memory-map` `RAMDisk` to XNU, appends
     `rd=md0` (unless the command line already has `rd=` or `rootdev=`), and
     puts the device tree and boot_args after the ramdisk so the VM never
     allocates its pages. If the initrd overlaps the load-window staging area
     (QEMU puts it at 0x08000000), PiBoot skips the load window so a received
     kernel cannot overwrite it.
   - `tools/make-hfs-ramdisk.py` builds `build/ramdisk.img`: a minimal HFS+
     volume with a root folder and `/dev`. `make ramdisk` builds it, `make
     full` builds it with the full kernel, and `make sdcard-full` makes an SD
     card image with a PiBoot `kernel.img` that embeds both the full kernel and
     the ramdisk. The real Pi's firmware passed no ATAGS (`atags 0x00000000`)
     with the `initramfs` and the legacy `ramfsfile`/`ramfsaddr` config lines,
     so the SD-card PiBoot image carries the ramdisk itself. The normal
     `make full` image still receives its initrd through ATAG_INITRD2 for the
     QEMU tests; `make test-sd-embedded` checks the embedded image.
   - `IOFindBSDRoot` turns the memory map's RAMDisk into md0, HFS+ mounts it
     read-only, `devfs_kernel_mount` mounts `/dev`, and `bsd_utaskbootstrap`
     creates the init process. `load_init_program` reaches
     `posix_spawn`/`execve` and panics with
     `Process 1 exec of /sbin/launchd failed, errno 2` because the minimal
     image has no userland; that is the current stopping point.
   - `_arm_return_to_user` now takes pending ASTs (with interrupts enabled)
     before restoring user state, so the first user thread runs
     `bsd_ast`/`bsdinit_task`.
   - `copyin`/`copyout`/`copyinstr` now call `vm_fault` for each user page
     (which also checks the map's protection), open the ARMv6
     reference/modify bits with `arm_fast_fault`, and then access the page
     through the current user pmap active in TTBR0. A plain bcopy to an
     unmapped user address no longer turns into a kernel abort.
   - `make test-full` boots with `-initrd` and checks `BSD root: md0` and the
     expected launchd failure; `make test` remains green (atomics 23, mmu 24,
     crt/string 51, timer/irq 17, piload). The platform expert still needs
     real CPU, interrupt-controller and timer provider classes, and phase 5's
     syscalls and commpage are still outstanding.

   **Status (2026-12-19, SDHCI storage): the microSD card is a BSD disk.**
   - `BCM2835PlatformExpert::configure()` now publishes every child of
     `/arm-io` as an `IOPlatformDevice`. The nubs are attached to the platform
     expert in the service plane (their DT-plane parent is still the original
     device-tree node), because `IOPlatformDevice::compareName()` and
     `getResources()` assume an `IOPlatformExpert` provider. The device tree's
     `arm-io` node now has `#address-cells`/`#size-cells` and a three-cell
     `ranges` property, so `IODTResolveAddressing()` resolves the peripheral
     `reg` values.
   - The new `iokit/Drivers/storage/drvBCM2835SDHCI` driver matches the
     `sdhci` node (`bcm2835,emmc`). It powers the EMMC block and reads its
     clock rate through the VideoCore property mailbox, resets the Arasan
     SDHCI controller, and identifies the card with CMD0/CMD8/ACMD41/CMD2/
     CMD3/CMD9/CMD7/CMD16. It parses CSD v1.0 (SDSC) and v2.0 (SDHC/SDXC)
     capacities and does PIO transfers with CMD17/18/24/25; multi-block
     transfers use auto CMD12. Register accesses are aligned 32-bit words with
     the BCM2835 two-SD-clock write delay.
   - The card is exposed as BSD `disk0` through a `bdevsw` entry with
     `DKIOCGET/SETBLOCKSIZE`, block-count, physical-block-size, writability
     and transfer-limit ioctls. A minimal `IOMedia` service carries `BSD
     Name`/`BSD Major`/`BSD Minor`, `Content = Apple_HFS` when the raw
     HFS/HFS+/HFSX signature is at offset 1024, and size/block-size
     properties, so `IOFindBSDRoot()` can find it. `/dev/disk0` is made by the
     `bcm2835_sdhci_devfs_init` pseudo-device hook after VFS init, because
     the IOKit driver starts before devfs is ready.
   - The driver reads the four primary MBR entries from sector 0 and
     exposes each valid partition as `disk0s1`–`disk0s4` (child `IOMedia` plus
     BSD minor 1–4, with `Base` and `Size`). It checks offset 1024 of each
     partition for the HFS/HFS+/HFSX signature and sets
     `Content = Apple_HFS` on that partition; the whole-disk media has
     `Leaf = false` when partitions exist. `IOMedia::matchPropertyTable()`
     now implements the family-specific `Content`/`Whole`/`Leaf` matching,
     which `IOFindBSDRoot()`'s default `Content = Apple_HFS` wait relies on.
   - `make test-sd` boots the full kernel with the HFS+ image attached as a
     raw SD card, no initrd, and `rd=disk0`. It checks the driver's card
     summary, `/dev/disk0`, the IOMedia boot-device path, `BSD root: disk0` and
     the expected launchd failure. The raw whole-disk path was also tested
     with a sparse 4 GiB SDHC image.
   - `make test-sd-mbr` wraps the HFS+ image in an MBR disk with a FAT
     partition and an HFS+ partition, boots with no `rd=`, and checks that
     the driver finds `disk0s2` through `Content = Apple_HFS`, creates
     `/dev/disk0s2`, and mounts it as the root. Both tests end at the expected
     launchd failure, and a temporary read/write-readback self-test passed
     for SDSC and SDHC.
   - Limitations: primary MBR partitions only (`disk0s1`–`disk0s4`); GPT and
     extended/logical partitions are not supported. (One data line and PIO only
     then; see the later note on DMA.) There is no card-detect interrupt or
     removal handling. A microSD card has no write-protect switch, so the driver
     always treats it as writable. The
     BCM2835's separate SDHOST controller is still unused. On a real Pi,
     `make sdcard-full` still boots the HFS+ ramdisk until userland exists;
     there is no FAT driver for the card's boot partition.
   - `tools/xnu-make` passes `-sect` to `kextsymboltool` because the ARM port
     does not yet define the complete export surface and loads no kexts. This
     lets a changed `MASTER.arm` regenerate the kernel symbol sets instead of
     failing the build on known-missing x86-only exports.
5. **iOS userland.** System call and Mach trap tables to match iOS 4.2.1,
   thread state, the commpage, then running dyld and launchd from an iOS
   4.2.1 `armv6` root filesystem.
   - iOS 4.2.1's own dyld and launchd run in QEMU from the user's system
     image (`boot/qemu-ios.sh`, image made by `tools/make-ios-sd.py`; neither
     the image nor anything in it belongs in this repository). dyld maps the
     shared cache, launchd starts launchctl, `fsck_hfs` checks both volumes,
     `/private/var` is mounted read-write, and launchd starts the services in
     `/System/Library/LaunchDaemons`, SpringBoard among them. The same runs on
     a real Pi Zero from its SD card (docs/REAL_HARDWARE.md).
   - Before iOS 5 the `mach_vm_*` types are 32-bit in MIG messages, and
     `shared_region_map_np` takes 32-bit mappings; the kernel converts both.
   - iOS expects its volumes at `/dev/disk0s1` and `/dev/disk0s2`, and fsck
     uses the raw devices, so the SD driver provides `disk0` and `rdisk0`.
     Writing through `rdisk0` has not been tested.
   - `bcopy()` has to handle overlapping areas. It did not, which corrupted
     HFS catalog nodes on the first real write to a volume.
   - Boot argument `systrace=1` logs every system call and user exception,
     `systrace=2` also Mach traps; `tools/systrace.py` adds the names.
     `systrace_name=<program>` limits it to programs of that name, which
     keeps the rest of iOS at its normal speed.
   - iOS chooses its settings by device, and a system image only has those of
     the device it was made for. The boot argument `iosdev=<board>,<model>`
     (`iosdev=N72DEV,iPod2,1` for the iPod touch 2G image) makes PiBoot put
     that name first in the device tree; without it the board is
     `RaspberryPi,Zero`. `boot/qemu-ios.sh` passes it.
   - **Activation.** A real iPod is `N72AP`. With that name lockdownd waits
     for an activation record, which a Pi cannot get, and SpringBoard shows
     "connect to iTunes". lockdownd takes a board whose name ends in `DEV`
     for a development board and counts it as activated. No file of Apple's
     is changed, and no server is asked. SpringBoard still finds the iPod's
     icon layout.
   - **Compressed files.** More than half of the files of the iOS system
     volume, all of its texts among them, are compressed (decmpfs). XNU
     leaves unpacking to an extension Apple never published;
     `bsd/kern/decmpfs_zlib.c` does it for types 3 (in an attribute) and 4
     (in the resource fork), the only ones on the volume. Without it iOS
     shows the names of its texts, such as `ENTER_PASSCODE`.
   - This needs the kernel option `hfs_compression` (`bsd/conf/MASTER.arm`).
     After an option changes, `config` can leave its header in
     `build/xnu/obj` empty, and objects are not rebuilt when a header
     changes: delete `build/xnu/obj` first if you built before.
   - **Passcode.** iOS asks a service named `AppleKeyStore` whether the
     device is locked and, if there is none, wants a passcode that nobody
     set. Ours (`iokit/Drivers/misc/drvPiKeyStore`) says that there is no
     passcode, so a passcode cannot be set and nothing on the card is
     protected. The keychain has it wrap (encrypt) the key of each item; ours
     only marks the key, as a Pi has no secret to wrap it with. Whoever has
     the card can read the keychain.
   - **Entitlements.** Programs ask a service named
     `AppleMobileFileIntegrity` what the code signature of another one allows
     it to ask for. Ours (`iokit/Drivers/misc/drvPiFileIntegrity`) reads that
     from the signature, which nobody checks. Without it, Safari cannot hand
     a profile to `profiled`, among others.
   - The folders of the data volume need the owners they have on an iPod:
     `securityd` does not run as root. Cards made before this was right are
     repaired with `make ios-repair-image` (`user/fixowners.c`).
   - configd needs `SystemPowerProfileOverrideDict` (or
     `SystemPowerProfiles`) on `IOPMrootDomain`: without them it changes a
     read-only dictionary and crashes. The platform expert publishes one with
     all sleep timers off.
   - With `systrace`, crashes and `kill()` also log the user call chain
     ("SC! ... stack"), and "SX" lines tell how each process ended
     and how long it ran. With `systrace_name=nothing` only these come.
     `IOS_SD_WRITE=1` keeps what iOS writes, such as its crash reports; use it
     on a copy of the image.
   - SpringBoard shows its lock screen about 65 s after the start in QEMU.
     It unlocks to the home screen, and Settings, Notes and Safari open; `IOS_SCREEN="50 74" boot/qemu-ios.sh`
     saves the screen at those times.
   - iOS has two system calls 1504.15.3 lacks, `pid_hibernate` (434) and
     `pid_shutdown_sockets` (435). All others it calls have a number here.
   - Our MIG gives back every port argument without looking whether there is
     one, so `ipc_port_release_send()` does.
   - Sound goes out over HDMI (`drvBCM2835Audio`). `HDMIAudio.cpp` packs
     44.1 kHz stereo into S/PDIF words, which DMA channel 5 feeds to the HDMI
     block; it uses the mode the firmware set, so the screen must take HDMI
     sound. The stream never stops, and carries silence between sounds: a
     screen may be mute for the first second or so of one, and lose a click.
     `BCM2835Audio.cpp` is the `IOAudio2Device` service CoreAudio
     looks for, with a ring and a clock page that programs map. Where there
     is no such hardware (QEMU), it keeps time and plays to nobody. When the
     last program stops, it logs how much it played, how loud the loudest
     sample was and how often it was late.
   - iOS's `VirtualAudio.plugin` makes an output only if the device ("Codec")
     has all the controls it sets. CoreAudio finds each by class, scope and
     element: `jack` and `dmut` on the output's element 0, the headphone's
     `vlme` and `mute` on element 1, and a source on both output and input.
     To iOS, HDMI is a headphone. The microphone it is told of is silent.
     After a set, the device tells every program the new value, in the third
     word of a `cval` note. If it is wrong there, iOS believes the volume is 0
     and mutes. iOS's volume scale is for earphones, so the driver takes each
     of its dB as half a dB.
   - The board has no clock that runs while it is off. `tools/piload` sends
     the time (UTC) over the console on connecting and every 10 seconds, and
     `PiConsoleHID` sets the calendar if it is 2 seconds off or more. Without
     a PC, mounting an HFS+ volume moves the calendar up to the volume's last
     change (`clock_raise_calendar()`), so time goes on from the last use.
   - iOS names its time zone with the link /var/db/timezone/localtime. Without
     it, a program that asks for the zone compares some 600 files, at each
     start. Minecraft PE then took more than the 20 s that iOS gives an app to
     start when nothing was in the file cache, such as after leaving a world,
     and was killed. `tools/make-ios-sd.py` now makes the link, for the PC's
     zone or `--time-zone`; on an older card, setting the zone in Settings >
     General > Date & Time makes it. iOS's rules are from 2010: Brazil still
     has summer time in them, so use America/Recife there, for one.
   - Boot argument `profile=1` prints where the processor is, 100 times a
     second, to the USB console. `tools/profile.py` adds up a log of it by
     process, function or thread, or over time (`--timeline 5`).
   - What it showed of Minecraft PE making a world, on a Pi Zero (three
     minutes: 166 s of making, 14 s of saving). The processor is never idle;
     the card matters only for the saving.
     - The processor ran at 700 MHz: the firmware leaves it to the system to
       ask for the Zero's 1000 MHz, and nothing did. `BCM2835PlatformExpert`
       now does, with the firmware's "turbo" tag (0x38009), at each start.
       With that, making took 85 s and saving 10 to 14 s. In eight
       minutes at full load the chip got to 48 degrees. The core and 3D
       clocks stay at 250 MHz. The boot argument
       `turbo=0` leaves 700 MHz; `clocks=5` logs clocks, temperature and the
       firmware's note of low voltage and throttling every 5 s.
     - SpringBoard took 37% (26% at 1000 MHz), by putting the game's
       picture on the screen in software. The picture lies on its side, so
       CoreAnimation's `image_sampler` reads down its columns, and waited
       for memory at nearly each pixel, for two reasons:
       - Rows of 1920 bytes use only a quarter of the cache's sets on the
         way down. `IOCoreSurface::spread_rows` makes the rows of such
         surfaces an odd number of cache lines long (1952 bytes).
       - A column goes through 160 pages of 4 KB, and the ARM1176 remembers
         64. `pmap.c` now joins 16 entries that fit into one large page of
         64 KB, for memory from `arm_contiguous_memory()`, and splits it
         before changing a part. Boot argument `largepages=0` turns that
         off, `largepages=2` allows it for all memory. `make test-threads`
         tests it (`thread_test.c`), on a Pi with `threadtest=1`.
     - The kernel's `memcpy` and `memset` now move whole cache lines, and
       the screen's rows are copied once instead of twice.
     - With all that, one view in the game went from 14.4 to about 18 pictures
       a second (16.7 without the longer rows), and SpringBoard's part from 36
       to 23%. The rest is the game's.
     - The game's own thread for it takes about half. It is Thumb code, which
       has no VFP instructions on ARMv6, so each sum of floats is a call.
   - Stopping a 3D job that never ends means a reset of the unit
     (`BCM2835V3D::restart`). Two things about it hung a Pi now and then:
     - The unit's clock must stand still while the reset begins and ends.
       With it running, 11 of 131 restarts left the unit unable to finish the
       next job; with it stopped, none of 128.
     - Cut off from the bus, the unit can still raise its interrupt, but all
       its registers read as 0xdeadbeef, so the handler can't stop it. The
       interrupt is off at the ARM's controller meanwhile.
   - `BCM2835SDHCI` used to wait for the card with the processor busy, over
     one data line. Now DMA channel 4 moves the data over four lines, and the
     driver sleeps until the controller's interrupt (GPU interrupt 62) says
     that all is done, a card's own work after a write included.
     - On an 8 GB card 64 reads of 64 KB went from 1.37 s, all of it with the
       processor busy, to 0.37 s and 0.01 s of processor. 256 reads of 4 KB
       went from 0.40 to 0.15 s. More would need the card's high-speed mode.
     - Saving a new world in Minecraft PE takes about 6 s instead of 10 to
       14, and the driver no longer shows up in a profile.
     - A transfer that fails by DMA is repeated by PIO, and after five of
       them the driver keeps to PIO. Boot arguments: `sddma=0` for PIO only,
       `sdbus=1` for one line.
     - `sdtest=1` compares DMA and PIO over parts of the card and measures
       both. `sdtest=2` also writes, behind the last partition, and puts back
       what was there; `make test-sd-mbr` does that in QEMU.
   - The battery is `PiPowerSource`, an `IOPMPowerSource` that is always full
     and on mains power. The class's own `init()` takes no personality, and
     matching calls the other one; without it no property is published.
   - An `ios-sd.img` made before 72896a9 fails the full `fsck_hfs` once it was
     not unmounted, and launchd then restarts for ever: make a new one.
   - The network goes over the USB console. `tools/piload --net` is the
     router: `tools/pi_net.py` answers ARP, DHCP and DNS, and opens a socket
     on the PC for each connection of the Pi's, so it needs no administrator
     and no driver. Ethernet frames travel among the console's other bytes
     (`pexpert/arm/console_net.h`), about 500 KB/s in each direction at once.
     The USB controller and the UART now raise interrupts; the 100 Hz poll
     stays for when they don't.
     Under QEMU the console is the UART, and about 50 KB/s is all it does.
   - Only one thread may take the frames that came in (`fReceiveLock`): a
     thread call can start again while its last run waits for memory. With
     two, the count of frames ran away, and the kernel used up all of its
     network packets (every thread then waits in `mbuf_slab_alloc`; iOS
     stands still with a black screen) or read past the end of the frames.
     `tools/piload --attach --status 4` shows such waits on a running board.
   - iOS asks for `stack_snapshot` when it reports a program that hangs. That
     call needs a debugger, so on ARM it returns `ENOTSUP`.
   - The screen goes the same way (`pexpert/arm/console_screen.h`). While a PC
     asks for it, `AppleM2CLCD` keeps a copy of the picture with 16 bits a
     pixel and marks the 16x16 tiles that changed; a thread packs them with
     the kernel's own deflate and sends 32 at a time, never more than 8 KB
     ahead, so that the network gets its turn. All of a picture goes out
     before a newer one is looked at, and the PC shows it once it is complete:
     about 10 to 16 a second on a Pi Zero while everything moves (2026-12-26). `tools/pi_screen.cs` draws it for `--touch`, and
     `tools/piload --screen FILE.png` keeps it in a file (`IOS_PICTURE` for
     `boot/qemu-ios.sh`), where it is the same as the HDMI picture
     of an upright app.
   - `PiNetwork` is `en0`. iOS's configd finds it in the I/O registry as an
     `IOEthernetInterface` with a unit number, and sets it up with DHCP by
     itself. It needs `IONetworkStack` to exist, too. The driver waits for the
     resource `IOBSD`: the network stack starts after I/O Kit.
   - The kernel must have `INET6`. mDNSResponder, which looks up names for
     all programs, closes its IPv4 socket if it can't have an IPv6 one, and no
     query ever leaves. The PC's router itself is IPv4 only.
   - After switching a kernel option (`xnu/bsd/conf/MASTER.arm`), build from
     scratch: neither the option's header nor the objects are always remade.
   - iOS speaks TLS 1.0 at most; 11 of 14 well-known sites refused it.
     `tools/pi_https.py` (`piload --net-https`) ends iOS's TLS connection on
     the PC and makes a modern one to the server. It makes a certificate for
     each server, signed by an authority of its own that iOS has to trust,
     and leaves alone servers whose own certificate the PC does not accept.
   - Weather and Stocks post XML to `http://iphone-wu.apple.com/dgw`, which no
     longer answers. With `piload --net-apps` that name is the router's, and
     `tools/pi_apps.py` answers from Open-Meteo and Yahoo Finance; the form was
     worked out from what the two programs read. Weather gives up unless a
     place has exactly six forecasts, and keeps a place's id as it gets it, so
     ours hold the coordinates and the name.
   - Google has removed the service YouTube uses (404). The App Store gets an
     answer whose certificate arrives damaged: its bytes above 127 have been
     replaced, as if it were text. Most likely that is why it gives up.
   - Known gaps: some `sysctl` and `proc_info` requests return `ENOTSUP`.
6. **Drivers.** SDHCI storage is now implemented as a DMA driver with
   primary MBR partition support; SDHOST, USB (DWC OTG) and a real
   touch panel remain.
   - **Display** (`iokit/Drivers/graphics/drvBCM2835Display`). iOS draws with
     its own window server, in software if there is no graphics chip, and
     needs two services from the kernel. `IOCoreSurfaceRoot` hands out
     pictures (IOSurface): numbered memory that several processes and the
     display share. `AppleM2CLCD`, an IOMobileFramebuffer, shows them and
     tells when a frame begins. Apple published neither; selectors and
     structures were worked out from the calls iOS makes.
   - `AppleM2CLCD` and not `AppleH1CLCD` or `AppleCLCD`: that is the display
     whose window server falls back to drawing in software.
   - iOS sees 320x480. The firmware's framebuffer has the shape of the
     connected screen, with ours in the middle, and scales it. Pictures are
     copied into it when they are swapped in; there is no page flipping, and
     frames are timed by a 60 Hz timer, not the screen's own signal.
   - Not supported: turned layers, video formats (planes) on the display.
   - **Apps in landscape.** iOS draws them on their side, for a screen that
     its owner turns. It also tells the touch panel's driver how the app in
     front is turned, with the property `GraphicsOrientation`: 1 upright, 2
     upside down, 3 with the top at the left edge, 4 at the right one. Our
     touch panel hands that to `AppleM2CLCD`, which turns the picture on its
     way to the framebuffer and asks the firmware for a framebuffer 320 rows
     high instead of 480, so that it fills the HDMI screen. This is for all
     apps, whatever they draw with. A PC can ask for a fixed turn (`r`, in
     `console_input.h`: the button "Turn" of `--touch`, or "turn 90" in
     `--input`), and so can the boot argument `turn=`: 0 to 3 quarters
     clockwise, or 4, the default, as the app is. The PC gets the picture as
     iOS draws it, and how to turn it; the file of `--screen` stays as drawn,
     as positions for `--input` are in it. `make test-syscalls` compares every
     pixel of the screen for each turn.
     On a Pi Zero a turned picture takes about 5 ms instead of 3: Minecraft's
     menu has 27.2 pictures a second with turning and 28.7 without. (Apps
     number the two sides the other way round from `GraphicsOrientation`:
     `UIInterfaceOrientation` 3 arrives as 4.)
   - All mailbox calls go through `pexpert/arm/pe_mbox.c`.
   - **Input** (`iokit/Drivers/hid/drvPiConsoleHID`). Touches and buttons
     come from a PC over the console: `tools/piload --touch` or `--input`
     sends short commands (`pexpert/arm/console_input.h`), which
     `pe_serial.c` takes out of what is typed.
   - iOS opens every service with the property `HIDServiceSupport`, through
     IOHIDFamily's plug-in, which only takes a class named
     `IOHIDEventService`. The plug-in maps an `IODataQueue`; each entry is a
     24-byte header and the events. In 4.2.1 an event has a 20-byte header,
     without the depth field of the published sources.
   - SpringBoard looks for a touch panel with usage page 13, usage 12, and
     wants a "hand" event with a "finger" event inside, positions from 0 to 1.
     Home and Power are the keys 0x40 and 0x30 of the consumer page.
   - Keys typed on the PC arrive as a third service, a keyboard (usage page 1,
     usage 6; keys are of page 7). It exists from the first key until
     the touch window closes, as iOS hides its own keyboard meanwhile. iOS
     takes it for a US keyboard, so the PC sends the keys that make the typed
     character there; accents are Option and a letter.
   - A real iPod's touch panel driver sends raw frames that Apple's
     MultitouchHID plug-in turns into such events. We leave that out.
   - **3D** (`iokit/Drivers/graphics/drvBCM2835V3D`), begun 2026-12-26. The
     goal is OpenGL ES 2.0 for iOS on the Pi's own 3D unit. The driver
     turns the unit on (the firmware's mailbox does it: "enable QPU") and,
     with the boot argument `v3dtest=1`, draws a triangle in memory, checks
     it and prints it. On a Pi Zero: 250 MHz, 3 slices of 4 processors, 320x480
     in 0.23 ms. QEMU has no such unit; there the driver leaves again.
   - Programs can use the unit since the same day (`v3d_user.h`): they get
     memory, map it, hand in jobs and wait for them.
     - The memory comes from 64 MB that the driver takes at the start, since
       V3D needs it contiguous. (Less if there is less; iOS has that much
       less.) It costs no kernel address space: `arm_contiguous_memory` uses
       the kernel's fixed view of all RAM. A second mapping used up
       `kernel_map` on the Pi, which then had no room for a thread's stack.
     - Programs always see it uncached. IOKit lets a program's flags replace
       those of `clientMemoryForType`, so the driver sets it in `doMap`;
       before that, programs read old pixels from the processor's cache.
     - Commands and shaders are checked while they are copied to where the
       program can't change them. That is Linux 5.10's code with some holes
       closed ("PiZXNU" in `vc4_*.c`). `make test-v3d-checks` tests it on
       the PC: bad jobs, and 800000 good ones and shaders with random damage.
     - A job that gets no further for half a second, or needs more than 2 MB
       for its lists of triangles, is stopped and counted. The unit is then
       reset with `PM_GRAFX`, after closing its bridges to the bus. Turning it
       off and on through the firmware did not bring it back.
     - The firmware gets V3D's interrupt as well, and stopped answering its
       mailbox at the first job, for good; it then can't slow down a hot
       chip either. The driver turns that interrupt off in the VideoCore's
       own controller (`VPU_INT_MASK1`). `clocks=5` shows whether the
       firmware still answers: 0 MHz means no.
     - `user/systest.c` tests all of it on a real Pi (`make systest-image`).
       200 jobs with one triangle on 320x480 take 72 ms, checks included.
     - For whoever writes shader records: without the clipping bit, V3D takes
       the coordinate shader's clip coordinates for the place on the screen.
   - How iOS 4.2.1 finds its OpenGL ES. `OpenGLES.framework` only hands each
     `gl` function on, through a table in the current context. For the table
     it knows two kinds of engine:
     - `GLEngine.bundle/GLEngine` in the framework's folder, which this iPod's
       iOS does not have, but looks for first. It must export
       `gliInitializeLibrary` and 18 more functions (`gliChoosePixelFormat`,
       `gliCreateContextWithShared`, `gliBindViewES`, `gliPresentViewES`
       ...), and is used if it offers a pixel format with the flag 0x100.
     - `MBXGLEngine.bundle`, for the iPod's own chip, if there is a service
       `AppleMBXDevice`. It has OpenGL ES 1.1 only.
   - The plan: give iOS the missing `GLEngine.bundle`, a program of our own.
     None of Apple's files has to change. If it is there it serves both
     versions of OpenGL ES, so it needs 1.1 as well.
     1. *Kernel* (done): contiguous memory that programs can map, drawing
        jobs, and waiting for them. V3D has no MMU and could read or
        overwrite everything, so the kernel checks each command and shader
        first.
     2. *Engine* (works in a program of our own): Mesa's OpenGL ES, shader
        compiler and `vc4` driver (MIT licence), built for ARMv6 iOS, on top
        of those calls. See below.
     3. *Bundle* (works in iOS, from a ramdisk): the `gli` functions,
        filling the context's table with Mesa's functions and presenting
        pictures as IOSurfaces. See below.
     4. *On the card* (done): iOS's system volume is full, so the bundle is
        in `kernel.img` (`make ios-gl-image`), as a ramdisk that `rdover=`
        puts over the framework's folder at each start. iOS's partitions
        stay as they are. It takes 9 MB of memory. On a Pi Zero, iOS starts
        from such a card and runs its apps.
   - **Mesa for iOS**: `tools/build-mesa.sh` fetches Mesa 20.3.5, applies
     `user/gles/mesa.patch` and builds it. No Apple SDK is needed:
     - `user/gles/include` has the C headers and the small part of the C++
       library that Mesa uses. `tools/ios-sdk` makes libraries to link with
       that contain only names; at run time iOS's own are used.
     - `user/gles/drm` and `v3d_drm.c` take the place of Linux's `libdrm`:
       Mesa's calls to the Linux driver become calls to `BCM2835V3D`.
     - iOS 4 has no thread-local variables, and aligns 64-bit values to 4
       bytes only, so atomic operations on them use a lock (`pzatomic.c`).
     - `user/gles/pzgl.c` makes contexts without a window.
   - `make gltest-image` makes `build/kernel.gl.img` for `tools/piload`: a
     ramdisk whose first program (`user/iosrun.c`) mounts iOS from the card,
     for reading only, and runs `user/gles/gltest.c` with iOS's libraries.
     It draws with OpenGL ES 2.0 and checks the pixels. QEMU has no V3D; there
     it ends with "no 3D unit". On a Pi Zero, all 17 checks passed, with:

     | | time | memory in use after it |
     |---|---|---|
     | first context | 0.33 s | 3.9 MB |
     | first shader program compiled and linked | 0.14 s | 9.4 MB |
     | a second one, with light, texture and fog | 0.045 s | 11.0 MB |
     | first drawing with a program (vc4 compiles then) | 0.02-0.03 s | 11.4 MB |
     | 100 pictures of 320x480, all of it textured | 0.13 s | 11.4 MB |

     The program is 8.5 MB. These are single runs, and small shaders.
   - **The engine** (`user/gles/engine`), built by the same script:
     - `functions.txt` lists the 297 functions that the framework hands on and
       their places in the table. `tools/make-gl-table.py` makes a C function
       for each: it drops the context that iOS passes first and calls Mesa.
     - The framework does not say when a thread changes its context, so each
       of these functions compares it with the thread's last one.
     - iOS makes no context without a renderer for `libGFXShared.dylib`, which
       looks for `GLRendererFloat*.bundle` in the framework's folder. Ours
       (`renderer.c`) has the 81 names it wants and does nothing.
     - Programs draw into memory of Mesa's. `presentRenderbuffer:` has the 3D
       unit copy that into the layer's next surface, upside down, since
       OpenGL's first row is the lowest.
     - The layer's surfaces always have 32 bits a pixel. For a program that
       asks for `kEAGLColorFormatRGB565`, iOS would also take 16-bit ones
       ('L565'), but a Pi Zero then showed the layer as if empty, though the
       surfaces had the right picture. Such a program still draws in 16 bits;
       the 3D unit converts in its copy.
     - Layers ask for surfaces with the memory region "PurpleGfxMem". Our
       kernel takes those from the 3D unit's memory, so that the unit can
       draw into them (`V3D_CALL_OPEN_SURFACE`). They are cached, because the
       window server reads them with the processor; the driver cleans the
       cache before and after each job that uses one.
   - `make eagltest-image` runs `user/gles/eagltest.c` like `gltest`, but
     through iOS's own `EAGLContext`, with a ramdisk's second volume over the
     framework's folder. On a Pi Zero all 52 checks passed, for OpenGL ES 1.1
     and 2.0. 100 pictures of 300x200 take 0.21 s.
   - `make cube-image` makes `build/kernel.cube.img`, which starts all of iOS
     from the card, with the engine and an app of ours (`user/gles/cube`) in
     place of YouTube. The boot argument `rdover=/folder,/another` puts the
     ramdisk's volumes over these folders before launchd starts; the engine
     and app are not written to the card. On a Pi Zero the app turned a cube
     in a `CAEAGLLayer` under a label of UIKit's, at 38 pictures a second,
     and at 24 with the screen shown on the PC.
   - `make app-image APP=<some.app>` starts iOS from the card with that app, an
     unpacked and unencrypted one for ARMv6, in place of YouTube. It can have
     50 MB: the ramdisk, which has the engine too, follows PiBoot's image
     instead of being in it, which must end below 16 MB. A game from the App Store of 48 MB, which draws
     without OpenGL ES, started this way and began a new game on a Pi Zero.
   - `make install-image APP=<some.app>` puts an installer (user/gles/installer)
     there instead. Opened in iOS, it copies the app to
     /var/mobile/Applications, compares every file, and puts away iOS's list of
     apps, which iOS makes again at the next start. The same game then started
     from the card alone. The installer makes a folder for each app from its
     bundle identifier, refuses an app that is there already, and leaves 16 MB
     free. Minecraft PE was installed beside the first game this way.
   - Launch Services has a list of its own
     (`/var/mobile/Library/Caches/com.apple.LaunchServices-032.csstore`), and
     SpringBoard gets an app's icon through it, by its bundle identifier.
     `lsd` fills it only when it is new; later apps come from `installd`.
     Both games had white icons without that. The installer now registers all
     apps in that folder (`registerApplication:` of
     `LSApplicationWorkspace`), also when its own app is there already, so
     running it once more mended them after the next start.
   - The first app of others that draws with the engine is Minecraft PE 0.6.1,
     with OpenGL ES 1.1: on a Pi Zero its menus, a new world, walking, the fog
     under water and a saved world work. Making the world took about three
     minutes; why, and how many pictures a second it draws, isn't measured.
   - PVRTC textures (`GL_IMG_texture_compression_pvrtc`), which iOS's games
     commonly use: V3D has only ETC1, so the engine unpacks them
     (`user/gles/engine/pvrtc.c`) when an app hands them over. Those without
     alpha become 16 bits a pixel, the others 32, which is 4 to 16 times the
     memory of the packed ones, out of V3D's 64 MB. 1024 x 1024 pixels take
     0.18 s (2 bits) to 0.28 s (4 bits) on a Pi Zero. For the weights of the
     2-bit format's words with gaps, the Khronos specification refers to the
     table with 0, 4 and 8; PowerVR's own decoder has 0, 3, 5 and 8, as here.
     `make test-pvrtc` compares sums of 200 random pictures with those of that
     decoder; `eagltest` draws all four formats. No game that uses them has
     been tried.
   - Missing in the engine: Apple's multisampling and fences, and textures
     over an IOSurface.
   - The kernel's debugging checks went through the list of free pages twice
     for each page of a contiguous request. For V3D's 64 MB that took more
     than 30 s of each start. Requests of over 1 MB are now checked once
     before and once after.
   iOS's other drivers need
   compatible replacements; that is beyond the kernel.
7. **Kernelcache.** Prelinked kexts (`__PRELINK_*`) the way iOS boots, so
   that drivers don't need a separate loader.

## Legal note

The XNU code is APSL 2.0 (see `xnu/APPLE_LICENSE`). This repository holds only
Apple's public source and new code. iOS 4.2.1 userland binaries are
Apple's copyrighted software, and nothing from them is ever committed here.
