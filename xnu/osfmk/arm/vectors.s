/*
 * Copyright (c) 2000-2007 Apple Computer, Inc. All rights reserved.
 *
 * @APPLE_OSREFERENCE_LICENSE_HEADER_START@
 * 
 * This file contains Original Code and/or Modifications of Original Code
 * as defined in and that are subject to the Apple Public Source License
 * Version 2.0 (the 'License'). You may not use this file except in
 * compliance with the License. The rights granted to you under the License
 * may not be used to create, or enable the creation or redistribution of,
 * unlawful or unlicensed copies of an Apple operating system, or to
 * circumvent, violate, or enable the circumvention or violation of, any
 * terms of an Apple operating system software license agreement.
 * 
 * Please obtain a copy of the License at
 * http://www.opensource.apple.com/apsl/ and read it before using this file.
 * 
 * The Original Code and all software distributed under the License are
 * distributed on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER
 * EXPRESS OR IMPLIED, AND APPLE HEREBY DISCLAIMS ALL SUCH WARRANTIES,
 * INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.
 * Please see the License for the specific language governing rights and
 * limitations under the License.
 * 
 * @APPLE_OSREFERENCE_LICENSE_HEADER_END@
 */

/*
 * PiZXNU: ARMv6 exception vectors and register save/restore.
 *
 * The table is one page, copied to 0xFFFF0000 by arm_exception_init()
 * (SCTLR.V = 1). Each vector is "ldr pc, [pc, #24]"; the eight handler
 * addresses follow the eight instructions.
 *
 * Every handler enters with lr = the PC to resume at (adjusted for IRQs and
 * aborts), SPSR = the interrupted CPSR. It stores lr/SPSR on the SVC stack
 * with SRSDB and switches to SVC mode; SP_svc is always valid: while a
 * thread runs in user mode it is the thread's kernel stack top. The source
 * mode is read from the saved CPSR:
 *
 *   - USR/SYS: save r0-r12, user sp/lr, pc, cpsr into thread->machine.uss
 *     (machine.upcb), zero far/fsr, run the handler on the kernel stack,
 *     then restore the user registers from uss and return to user.
 *   - SVC (kernel): build an arm_saved_state below the interrupted kernel
 *     stack, run the handler, then restore the complete kernel state.
 *
 * arm_dispatch_exception() and arm_exception_check_ast() are in trap.c.
 */

#include <assym.s>

#define MODE_USR	0x10
#define MODE_SVC	0x13
#define MODE_SYS	0x1f
#define PSR_I		0x80
#define PSR_F		0x40

#define T_UNDEF		1
#define T_SWI		2
#define T_PABT		3
#define T_DABT		4
#define T_IRQ		6

	.syntax unified
	.code	32
	.text
	.align	2

/*
 * The vector page.  Four KB aligned so it can be mapped at 0xFFFF0000.
 */
	.align	12
	.globl	_arm_exception_vectors
_arm_exception_vectors:
	ldr	pc, [pc, #0x18]		/* 0x00 reset */
	ldr	pc, [pc, #0x18]		/* 0x04 undefined instruction */
	ldr	pc, [pc, #0x18]		/* 0x08 SWI */
	ldr	pc, [pc, #0x18]		/* 0x0c prefetch abort */
	ldr	pc, [pc, #0x18]		/* 0x10 data abort */
	ldr	pc, [pc, #0x18]		/* 0x14 reserved */
	ldr	pc, [pc, #0x18]		/* 0x18 IRQ */
	ldr	pc, [pc, #0x18]		/* 0x1c FIQ */
	.word	arm_vec_reset
	.word	arm_vec_undef
	.word	arm_vec_swi
	.word	arm_vec_pabt
	.word	arm_vec_dabt
	.word	arm_vec_reserved
	.word	arm_vec_irq
	.word	arm_vec_fiq

/* Reset, reserved and FIQ should never be taken. */
arm_vec_reset:
	b	arm_vec_reset
arm_vec_reserved:
	b	arm_vec_reserved
arm_vec_fiq:
	b	arm_vec_fiq

/*
 * Prologue: enter mode-specific handler, SRSDB onto the SVC stack, switch to
 * SVC, push the exception number and source r0. After this the stack is
 *
 *	[sp + 0]  exception number
 *	[sp + 4]  source r0
 *	[sp + 8]  return PC (lr at exception time)
 *	[sp + 12] source CPSR (SPSR at exception time)
 */
arm_vec_undef:
	srsdb	sp!, #MODE_SVC
	cps	#MODE_SVC
	push	{r0}
	mov	r0, #T_UNDEF
	push	{r0}
	b	arm_common_entry

arm_vec_swi:
	srsdb	sp!, #MODE_SVC
	cps	#MODE_SVC
	push	{r0}
	mov	r0, #T_SWI
	push	{r0}
	b	arm_common_entry

arm_vec_pabt:
	sub	lr, lr, #4		/* faulting instruction */
	srsdb	sp!, #MODE_SVC
	cps	#MODE_SVC
	push	{r0}
	mov	r0, #T_PABT
	push	{r0}
	b	arm_common_entry

arm_vec_dabt:
	sub	lr, lr, #8		/* faulting instruction */
	srsdb	sp!, #MODE_SVC
	cps	#MODE_SVC
	push	{r0}
	mov	r0, #T_DABT
	push	{r0}
	b	arm_common_entry

arm_vec_irq:
	sub	lr, lr, #4		/* interrupted instruction */
	srsdb	sp!, #MODE_SVC
	cps	#MODE_SVC
	push	{r0}
	mov	r0, #T_IRQ
	push	{r0}
	b	arm_common_entry

/*
 * Decide whether the interrupted context was user or kernel from the saved
 * CPSR at [sp + 12]. r0 is free here (source r0 is on the stack).
 */
arm_common_entry:
	ldr	r0, [sp, #12]
	and	r0, r0, #0x1f
	cmp	r0, #MODE_USR
	beq	arm_user_entry
	cmp	r0, #MODE_SYS
	beq	arm_user_entry
	b	arm_kernel_entry

/*
 * Exception taken from user mode: save the user registers into machine.uss
 * and run the handler on a fresh kernel stack. r0 ends as &uss.
 */
arm_user_entry:
	mrc	p15, 0, r0, c13, c0, 4		/* current_thread */
	add	r0, r0, #TH_USS			/* &uss */

	/* r1-r12 live at uss + 4 .. uss + 48; r0 is the base, not in the list. */
	add	r0, r0, #4
	stmia	r0, {r1-r12}
	sub	r0, r0, #4			/* back to &uss */

	/* The source r0, PC, CPSR and exception number are on our stack. */
	ldr	r1, [sp, #4]
	str	r1, [r0, #SS_R0]
	ldr	r1, [sp, #8]
	str	r1, [r0, #SS_PC]
	ldr	r1, [sp, #12]
	str	r1, [r0, #SS_CPSR]
	ldr	r1, [sp, #0]
	str	r1, [r0, #SS_EXC]

	/* far/fsr are filled in by sleh_abort() from CP15; clear them here. */
	mov	r1, #0
	str	r1, [r0, #SS_FAR]
	str	r1, [r0, #SS_FSR]

	/* Read the banked user sp/lr through SYS mode. */
	msr	cpsr_c, #(MODE_SYS | PSR_I | PSR_F)
	mov	r1, sp
	mov	r2, lr
	msr	cpsr_c, #(MODE_SVC | PSR_I | PSR_F)
	str	r1, [r0, #SS_SP]
	str	r2, [r0, #SS_LR]

	/* Run the C handler on the thread's kernel stack. */
	sub	r1, r0, #TH_USS
	ldr	sp, [r1, #TH_KSTACKPTR]
	bl	_arm_dispatch_exception
	b	_arm_return_to_user

/*
 * Exception taken from kernel (SVC) mode: build an arm_saved_state on the
 * interrupted kernel stack and run the handler on it. The stack is
 *
 *	[sp + SS_SIZE + 0]  exception number
 *	[sp + SS_SIZE + 4]  source r0
 *	[sp + SS_SIZE + 8]  return PC
 *	[sp + SS_SIZE + 12] source CPSR
 *
 * and the saved kernel sp before the exception is sp + SS_SIZE + 16.
 */
arm_kernel_entry:
	sub	sp, sp, #SS_SIZE
	ldr	r0, [sp, #(SS_SIZE + 4)]	/* source r0 */
	stmia	sp, {r0-r12}
	str	lr, [sp, #SS_LR]		/* interrupted kernel lr */
	add	r0, sp, #(SS_SIZE + 16)
	str	r0, [sp, #SS_SP]

	ldr	r0, [sp, #(SS_SIZE + 8)]
	str	r0, [sp, #SS_PC]
	ldr	r0, [sp, #(SS_SIZE + 12)]
	str	r0, [sp, #SS_CPSR]
	ldr	r0, [sp, #(SS_SIZE + 0)]
	str	r0, [sp, #SS_EXC]
	mov	r0, #0
	str	r0, [sp, #SS_FAR]
	str	r0, [sp, #SS_FSR]

	mov	r0, sp
	bl	_arm_dispatch_exception

	/*
	 * Restore the full kernel state and return to the interrupted PC.
	 * The handler may have run with interrupts on. clrex: the interrupted
	 * code may be between LDREX and STREX, and other threads or handlers
	 * may have changed the word since; its STREX has to fail.
	 */
	cpsid	if
	clrex
	ldr	r0, [sp, #SS_CPSR]
	msr	spsr_cxsf, r0
	ldmia	sp, {r0-r14, pc}^
