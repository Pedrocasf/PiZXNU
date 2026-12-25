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
 * PiZXNU: ARM kernel context switch and thread entry/exit.
 *
 * The kernel context of a thread is the callee-saved set r4-r11, sp, lr in
 * a struct arm_kernel_saved_state at the top of its kernel stack
 * (machine.kstackptr, STACK_IKS). machine_switch_context() saves the old
 * thread there unless a continuation is supplied (then the old stack is
 * freed by thread_dispatch and the thread resumes through thread_continue
 * on a fresh stack), and loads the new thread's state.
 *
 * A fresh stack is initialized by machine_stack_attach() with lr =
 * thread_continue and r0 will be the thread switched from, exactly like
 * the Intel and PowerPC ports' Thread_continue trampoline.
 *
 * current_thread (TPIDRPRW) and the user thread pointer (TPIDRURO,
 * machine.cthread_self) are set as part of the switch.
 */

#include <assym.s>

#define MODE_USR	0x10
#define MODE_SVC	0x13
#define MODE_SYS	0x1f
#define PSR_I		0x80
#define PSR_F		0x40

	.syntax unified
	.code	32
	.text
	.align	2

/*
 * thread_t arm_switch_context(old r0, continuation r1, new r2)
 * Called from machine_switch_context().
 */
	.globl	_arm_switch_context
_arm_switch_context:
	/* Save the old thread's callee-saved state unless it has a continuation. */
	cmp	r1, #0
	bne	1f
	ldr	r3, [r0, #TH_KSTACKPTR]
	stmia	r3, {r4-r11}
	str	sp, [r3, #KSS_SP]
	str	lr, [r3, #KSS_LR]
1:
	/* Load the new thread's state. */
	ldr	r3, [r2, #TH_KSTACKPTR]
	ldr	sp, [r3, #KSS_SP]
	ldr	lr, [r3, #KSS_LR]
	ldmia	r3, {r4-r11}

	/* The new thread is now current; r0 still holds the old thread. */
	mcr	p15, 0, r2, c13, c0, 4		/* TPIDRPRW = new */
	ldr	r3, [r2, #TH_CTH_SELF]
	mcr	p15, 0, r3, c13, c0, 3		/* TPIDRURO = new->cthread_self */

	bx	lr

/*
 * void arm_load_context(thread_t new)
 * Start the first thread on this CPU. Never returns.
 */
	.globl	_arm_load_context
_arm_load_context:
	ldr	r3, [r0, #TH_KSTACKPTR]
	ldr	sp, [r3, #KSS_SP]
	ldr	lr, [r3, #KSS_LR]
	ldmia	r3, {r4-r11}

	mcr	p15, 0, r0, c13, c0, 4		/* TPIDRPRW = new */
	ldr	r3, [r0, #TH_CTH_SELF]
	mcr	p15, 0, r3, c13, c0, 3		/* TPIDRURO = new->cthread_self */

	mov	r0, #0				/* no old thread */
	bx	lr

/*
 * void call_continuation(thread_continue_t continuation,
 *                        void *parameter, wait_result_t wresult)
 *
 * Switch to the thread's kernel stack and invoke the continuation.
 * Never returns (if it did, the thread would be terminated).
 */
	.globl	_call_continuation
_call_continuation:
	mrc	p15, 0, r3, c13, c0, 4		/* current_thread */
	ldr	sp, [r3, #TH_KSTACKPTR]		/* fresh stack below the saved state */

	mov	r12, r0
	mov	r0, r1				/* parameter */
	mov	r1, r2				/* wait_result */
	mov	r7, #0				/* terminate frame chain */

	blx	r12
	/* The continuation should not return; clean up if it does. */
	mrc	p15, 0, r0, c13, c0, 4
	bl	_thread_terminate
2:	b	2b

/*
 * Return to user mode with the current thread's saved user state
 * (machine.uss). This is the common tail of thread_exception_return()
 * and of every exception taken from user mode.
 *
 * In SVC mode with IRQs masked. The user's saved CPSR is placed in
 * SPSR_svc and the user's r0-r12, sp and lr are restored with a short
 * detour through SYS mode so that the banked user sp/lr can be written.
 * SVC sp is left at the thread's kernel stack top (machine.kstackptr) so
 * that the next exception has the whole stack below it.
 */
	.globl	_arm_return_to_user
_arm_return_to_user:
	cpsid	if

	mrc	p15, 0, r0, c13, c0, 4		/* current_thread */
	ldr	r1, [r0, #TH_UPCB]
	cmp	r1, #0
	beq	arm_return_from_kernel_thread

	/*
	 * Take pending ASTs before returning to user mode.  This is also what
	 * runs bsd_ast()/bsdinit_task() for the first user thread, whose initial
	 * thread_bootstrap_return() enters here before it has an entry point.
	 */
	bl	_arm_exception_check_ast
	cpsid	if
	mrc	p15, 0, r0, c13, c0, 4		/* reload current_thread */

	clrex					/* an interrupted user STREX must fail */
	add	r0, r0, #TH_USS			/* &uss */

	ldr	r1, [r0, #SS_CPSR]
	msr	spsr_cxsf, r1

	/* Write the user-mode sp/lr through the SYS register bank. */
	msr	cpsr_c, #(MODE_SYS | PSR_I | PSR_F)
	ldr	sp, [r0, #SS_SP]
	ldr	lr, [r0, #SS_LR]
	msr	cpsr_c, #(MODE_SVC | PSR_I | PSR_F)

	/* Leave SVC sp at the kernel stack top for the next exception. */
	sub	r1, r0, #TH_USS
	ldr	sp, [r1, #TH_KSTACKPTR]

	/* Restore r0-r12 from uss using lr_svc as the base pointer. */
	mov	lr, r0
	ldmia	lr, {r0-r12}
	ldr	lr, [lr, #SS_PC]
	movs	pc, lr				/* CPSR = SPSR, PC = user pc */

/*
 * A kernel thread (machine.upcb == NULL) must never enter user mode: it has
 * no user state to restore. This catches such a bug with the caller address.
 */
arm_return_from_kernel_thread:
	mov	r1, lr
	mov	r2, r7
	mov	r3, sp
	bl	_arm_bad_user_return
	b	arm_return_from_kernel_thread

/*
 * Called from C (e.g. thread_syscall_return) to return to user mode.
 * thread_bootstrap_return is the first continuation of a user thread.
 */
	.globl	_thread_bootstrap_return
	.globl	_thread_exception_return
_thread_bootstrap_return:
_thread_exception_return:
	b	_arm_return_to_user
