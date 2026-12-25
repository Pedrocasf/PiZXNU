/*
 * PiBoot entry. The VideoCore firmware loads kernel.img at 0x8000 and jumps
 * here in SVC mode, MMU and D-cache off, with r0 = 0, r1 = machine type,
 * r2 = ATAGS/DTB pointer. QEMU's -kernel with an ELF image enters the same way.
 */
#define RELOC_SCRATCH	0x02000000

	.syntax unified
	.arm
	.section .text.start, "ax"
	.globl _start
_start:
	cpsid	if

	/*
	 * PiBoot is linked at 0x8000, where the firmware puts kernel.img. If we
	 * were loaded elsewhere (QEMU loads raw images at 0x10000; kernel_old=1
	 * loads at 0), move to 0x8000 first. The image is copied in two steps
	 * through a scratch area at 32 MB so that no copy overwrites the code doing
	 * the copying. Only r4-r9 are used: r0-r2 hold the firmware's arguments.
	 */
	adr	r4, _start			/* where we are */
	ldr	r5, =_start			/* where we belong */
	cmp	r4, r5
	beq	Lrelocated
	ldr	r6, =__image_end
	sub	r6, r6, r5			/* image length */
	ldr	r7, =RELOC_SCRATCH
	mov	r9, r7
	add	r6, r6, r7			/* end of scratch copy */
1:	ldr	r8, [r4], #4			/* image -> scratch */
	str	r8, [r7], #4
	cmp	r7, r6
	blo	1b
	mov	r8, #0
	mcr	p15, 0, r8, c7, c5, 0		/* invalidate I-cache */
	mcr	p15, 0, r8, c7, c5, 4		/* flush prefetch buffer */
	/* Continue in the scratch copy, at the same offset as Lscratch. */
	adr	r8, Lscratch
	sub	r8, r8, r4			/* r4 advanced to the image end... */
	add	r8, r8, r6			/* ...so offset from end + scratch end */
	bx	r8
Lscratch:
	ldr	r7, =_start			/* scratch -> 0x8000 */
2:	ldr	r8, [r9], #4
	str	r8, [r7], #4
	cmp	r9, r6
	blo	2b
	mov	r8, #0
	mcr	p15, 0, r8, c7, c5, 0
	mcr	p15, 0, r8, c7, c5, 4
	ldr	pc, =Lrelocated

Lrelocated:
	ldr	sp, =__stack_top

	/* Zero .bss, keeping r0-r2 for piboot_main. */
	ldr	r4, =__bss_start
	ldr	r5, =__bss_end
	mov	r6, #0
1:	cmp	r4, r5
	strlo	r6, [r4], #4
	blo	1b

	bl	piboot_main
2:	mcr	p15, 0, r6, c7, c0, 4	/* wait for interrupt */
	b	2b

/*
 * void piboot_jump(uint32_t entry, uint32_t boot_args_phys)
 * Cleans up caches and enters the kernel with r0 = &boot_args.
 */
	.globl piboot_jump
piboot_jump:
	mov	r4, r0
	mov	r0, r1
	mov	r1, #0
	mcr	p15, 0, r1, c7, c10, 0	/* clean D-cache */
	mcr	p15, 0, r1, c7, c10, 4	/* DSB */
	mcr	p15, 0, r1, c7, c5, 0	/* invalidate I-cache */
	mcr	p15, 0, r1, c7, c5, 6	/* flush branch predictor */
	mcr	p15, 0, r1, c7, c5, 4	/* flush prefetch buffer */
	bx	r4

/*
 * void piboot_chain(uint32_t addr, uint32_t r0, uint32_t r1, uint32_t r2)
 * Starts a PiBoot image received by the loader. It relocates itself to
 * 0x8000 (see _start), so it may sit anywhere outside 0x8000-0x01000000.
 */
	.globl piboot_chain
piboot_chain:
	mov	r4, r0
	mov	r0, r1
	mov	r1, r2
	mov	r2, r3
	mov	r3, #0
	mcr	p15, 0, r3, c7, c10, 0	/* clean D-cache */
	mcr	p15, 0, r3, c7, c10, 4	/* DSB */
	mcr	p15, 0, r3, c7, c5, 0	/* invalidate I-cache */
	mcr	p15, 0, r3, c7, c5, 6	/* flush branch predictor */
	mcr	p15, 0, r3, c7, c5, 4	/* flush prefetch buffer */
	bx	r4
