/*
 * PiBoot entry. The VideoCore firmware loads kernel.img at 0x8000 and jumps
 * here in SVC mode, MMU and D-cache off, with r0 = 0, r1 = machine type,
 * r2 = ATAGS/DTB pointer. QEMU's -kernel with an ELF image enters the same way.
 */
	.syntax unified
	.arm
	.section .text.start, "ax"
	.globl _start
_start:
	cpsid	if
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
