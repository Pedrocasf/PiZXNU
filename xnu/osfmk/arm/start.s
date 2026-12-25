/*
 * PiZXNU: ARMv6 (ARM1176JZF-S) kernel entry.
 *
 * Entered from the loader with the MMU and caches off, running at a
 * physical address, with r0 = physical address of boot_args. Builds the
 * first-level translation table with 1 MB sections:
 *
 *   [physBase, physBase + memSize)  identity, so this code keeps running
 *                                    while the MMU comes on
 *   virtBase + n -> physBase + n    kernel RAM window, cacheable
 *   ARM_EARLY_IO_VIRT -> 0x20000000 BCM2835 peripherals, device memory
 *
 * then turns the MMU on and continues at the linked virtual address,
 * calling arm_init(boot_args *) with a virtual pointer.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */

#include <arm/early_io.h>

/* ARMv6 short-descriptor section entries (XP=1). */
#define L1_SECT		0x2
#define L1_B		(1 << 2)
#define L1_C		(1 << 3)
#define L1_XN		(1 << 4)
#define L1_AP_KRW	(1 << 10)		/* privileged RW, user none */
#define L1_TEX(x)	((x) << 12)
/* Normal memory, inner/outer write-back write-allocate. */
#define L1_RAM		(L1_SECT | L1_AP_KRW | L1_TEX(1) | L1_C | L1_B)
/* Shared device memory, never executable. */
#define L1_DEVICE	(L1_SECT | L1_AP_KRW | L1_XN | L1_B)

/* boot_args offsets */
#define BA_VIRTBASE	4
#define BA_PHYSBASE	8
#define BA_MEMSIZE	12

/* SCTLR bits */
#define SCTLR_M		(1 << 0)
#define SCTLR_A		(1 << 1)
#define SCTLR_C		(1 << 2)
#define SCTLR_Z		(1 << 11)
#define SCTLR_I		(1 << 12)
#define SCTLR_V		(1 << 13)
/*
 * U: ARMv6 unaligned loads and stores. The compiler relies on it, and so do
 * packed on-disk structures (HFS+ keys). With U clear, a real ARM1176 rotates
 * the data of an unaligned load without any fault; QEMU ignores the bit.
 */
#define SCTLR_U		(1 << 22)
#define SCTLR_XP	(1 << 23)

	.syntax unified
	.code	32		/* ARM state; not ".arm": XNU's build defines "arm" */
	.text
	.align	2
	.globl	__start
__start:
	cpsid	if
	mov	r11, r0				/* r11 = boot_args (phys) */
	ldr	r9, [r11, #BA_VIRTBASE]
	ldr	r10, [r11, #BA_PHYSBASE]
	sub	r8, r9, r10			/* r8 = virt - phys */

	/* r4 = translation table (phys); it is linked at a virtual address. */
	ldr	r4, Lbootpt
	sub	r4, r4, r8

	/* Clear all 4096 entries. */
	mov	r0, r4
	add	r1, r4, #0x4000
	mov	r2, #0
1:	str	r2, [r0], #4
	cmp	r0, r1
	blo	1b

	/* r5 = number of 1 MB sections of RAM, rounded up. */
	ldr	r5, [r11, #BA_MEMSIZE]
	add	r5, r5, #0x00100000
	sub	r5, r5, #1
	lsr	r5, r5, #20

	/* Identity and kernel-window mappings. */
	mov	r6, #0
2:	add	r0, r10, r6, lsl #20		/* physical address of this section */
	ldr	r1, Lram_attr
	orr	r1, r0, r1
	str	r1, [r4, r0, lsr #18]		/* identity: index = pa >> 20, x4 */
	add	r2, r9, r6, lsl #20		/* virtual address in the window */
	str	r1, [r4, r2, lsr #18]
	add	r6, r6, #1
	cmp	r6, r5
	blo	2b

	/* Early I/O window: 16 sections of peripherals. */
	ldr	r0, Lio_phys
	ldr	r2, Lio_virt
	ldr	r1, Ldev_attr
	mov	r6, #16
3:	orr	r3, r0, r1
	str	r3, [r4, r2, lsr #18]
	add	r0, r0, #0x100000
	add	r2, r2, #0x100000
	subs	r6, r6, #1
	bne	3b

	/* Invalidate caches and TLBs, then load the translation registers. */
	mov	r0, #0
	mcr	p15, 0, r0, c7, c7, 0		/* invalidate I and D caches */
	mcr	p15, 0, r0, c8, c7, 0		/* invalidate unified TLB */
	mcr	p15, 0, r0, c7, c10, 4		/* DSB */
	mcr	p15, 0, r0, c2, c0, 2		/* TTBCR = 0: TTBR0 covers everything */
	orr	r1, r4, #0x09			/* inner cacheable, outer WBWA walks */
	mcr	p15, 0, r1, c2, c0, 0		/* TTBR0 */
	mcr	p15, 0, r1, c2, c0, 1		/* TTBR1 */
	mcr	p15, 0, r0, c13, c0, 1		/* CONTEXTIDR: ASID 0 */
	ldr	r1, Ldacr
	mcr	p15, 0, r1, c3, c0, 0		/* domain 0: client */

	mrc	p15, 0, r0, c1, c0, 0
	ldr	r1, Lsctlr_set
	orr	r0, r0, r1
	bic	r0, r0, #SCTLR_A
	bic	r0, r0, #SCTLR_V
	mcr	p15, 0, r0, c1, c0, 0
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 4		/* flush prefetch buffer */

	/* Now at the identity mapping; jump to the linked address. */
	ldr	pc, Lvirt_start

Lvirt_entry:
	ldr	sp, Lstack_top
	mov	r7, #0				/* terminate frame chain */
	add	r0, r11, r8			/* boot_args (virt) */
	bl	_arm_init
4:	mov	r0, #0
	mcr	p15, 0, r0, c7, c0, 4		/* wait for interrupt */
	b	4b

	.align	2
Lbootpt:	.long	_arm_bootpt
Lram_attr:	.long	L1_RAM
Ldev_attr:	.long	L1_DEVICE
Lio_phys:	.long	ARM_EARLY_IO_PHYS
Lio_virt:	.long	ARM_EARLY_IO_VIRT
Ldacr:		.long	0x55555555
Lsctlr_set:	.long	(SCTLR_M | SCTLR_C | SCTLR_Z | SCTLR_I | SCTLR_U | SCTLR_XP)
Lvirt_start:	.long	Lvirt_entry
Lstack_top:	.long	_arm_bootstack + 0x4000

/*
 * First-level translation table (16 KB, 16 KB aligned): later the kernel
 * pmap's table (TTBR1), see pmap.c. And the boot stack.
 */
	.globl	_arm_bootpt
	.zerofill __DATA, __bootpt, _arm_bootpt, 0x4000, 14
	.zerofill __DATA, __bootstack, _arm_bootstack, 0x4000, 12
