/*
 * Copyright (c) 2000-2006 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: ARM machine-dependent thread state.
 *
 * Layout choices:
 *  - A thread's user registers live in machine.uss (struct arm_saved_state),
 *    in the order of arm_thread_state (r0-r12, sp, lr, pc, cpsr), which is
 *    the iOS ABI; the exception vectors save straight into it.
 *  - The kernel context saved by Switch_context (r4-r11, sp, lr) sits at the
 *    top of the thread's kernel stack, as on later ARM xnu; machine.kstackptr
 *    points at it.
 *  - The current thread is kept in TPIDRPRW (privileged-only), leaving
 *    TPIDRURO for the user-visible thread pointer (cthread_self).
 */
#ifndef	_ARM_THREAD_H_
#define _ARM_THREAD_H_

#include <mach/boolean.h>
#include <mach/arm/vm_types.h>
#include <mach/thread_status.h>
#include <kern/lock.h>
#include <kern/clock.h>

/* Registers saved on any exception taken from user or kernel mode. */
struct arm_saved_state {
	uint32_t	r[13];		/* r0-r12 */
	uint32_t	sp;		/* r13 */
	uint32_t	lr;		/* r14 */
	uint32_t	pc;		/* r15 */
	uint32_t	cpsr;
	uint32_t	far;		/* fault address (data/prefetch aborts) */
	uint32_t	fsr;		/* fault status */
	uint32_t	exception;	/* which vector */
};
typedef struct arm_saved_state arm_saved_state_t;

/* VFPv2 on the ARM1176JZF-S: 32 single (16 double) registers. */
struct arm_vfpsaved_state {
	uint32_t	r[32];
	uint32_t	fpscr;
	uint32_t	fpexc;
};
typedef struct arm_vfpsaved_state arm_vfpsaved_state_t;

/* Callee-saved registers, saved by Switch_context at the top of the kernel stack. */
struct arm_kernel_saved_state {
	uint32_t	r[8];		/* r4-r11 */
	uint32_t	sp;
	uint32_t	lr;
};
typedef struct arm_kernel_saved_state arm_kernel_saved_state_t;

struct cpu_data;

struct machine_thread {
	arm_saved_state_t	*upcb;		/* user state: &uss for user threads, else NULL */
	arm_saved_state_t	uss;		/* user registers */
	arm_vfpsaved_state_t	uvfp;		/* user VFP registers */
	boolean_t		vfp_valid;	/* uvfp holds live state */
	vm_offset_t		kstackptr;	/* top of kernel stack: arm_kernel_saved_state */
	unsigned int		preemption_count;
	struct cpu_data		*CpuDatap;	/* the cpu this thread runs on */
#ifdef	MACH_BSD
	uint64_t		cthread_self;	/* user thread pointer (TPIDRURO) */
	uint64_t		cthread_data;
#endif
};

/* Size in words of each thread state flavor, indexed by flavor (status.c). */
__private_extern__ unsigned int _MachineStateCount[];

#define USER_REGS(th)		((th)->machine.upcb)
#define	user_pc(th)		((th)->machine.upcb->pc)
#define act_machine_state_ptr(th)	(thread_state_t)USER_REGS(th)

extern struct arm_saved_state *find_user_regs(thread_t);
extern struct arm_saved_state *get_user_regs(thread_t);
extern struct arm_vfpsaved_state *find_user_vfp(thread_t);

extern void *act_thread_csave(void);
extern void act_thread_catt(void *ctx);
extern void act_thread_cfree(void *ctx);

#define	GET_RETURN_PC(addr)	((vm_offset_t)__builtin_return_address(0))

/* Where Switch_context keeps the kernel context of a thread with this stack. */
#define STACK_IKS(stack)	\
	((vm_offset_t)(stack) + KERNEL_STACK_SIZE - sizeof(struct arm_kernel_saved_state))

#endif	/* _ARM_THREAD_H_ */
