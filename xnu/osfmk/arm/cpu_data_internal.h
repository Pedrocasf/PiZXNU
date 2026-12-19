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
 * PiZXNU: per-CPU data for the ARM1176 (one core: cpu_data_master).
 *
 * Shared code accesses the CPU only through the <machine/cpu_data.h>
 * interface (current_thread, preemption) and the functions in
 * machine_routines.c; the layout is private to osfmk/arm. A few fields
 * mirror the Intel per-CPU block so the machine-independent pieces can
 * find the active AST mask, the event timer, and the processor.
 */
#ifndef _ARM_CPU_DATA_INTERNAL_H_
#define _ARM_CPU_DATA_INTERNAL_H_

#ifdef	MACH_KERNEL_PRIVATE

#include <mach/boolean.h>
#include <mach/mach_types.h>
#include <kern/queue.h>
#include <kern/ast.h>
#include <kern/thread.h>
#include <machine/cpu_data.h>

typedef struct rtclock_timer {
	queue_head_t	queue;		/* timer queue */
	uint64_t	deadline;	/* next expiration, absolute time */
	boolean_t	is_set;		/* deadline is armed */
	boolean_t	has_expired;	/* currently running the queue */
} rtclock_timer_t;

struct cpu_data {
	int		cpu_number;
	int		cpu_type;
	int		cpu_subtype;
	int		cpu_threadtype;
	struct processor *cpu_processor;
	ast_t		cpu_pending_ast;	/* ast_pending() */
	boolean_t	cpu_running;
	int		cpu_interrupt_level;	/* exceptions taken, for ml_at_interrupt_context */
	int		cpu_preemption_level;
	int		cpu_debugger_active;
	vm_offset_t	cpu_kernel_stack;
	vm_offset_t	cpu_active_stack;
	vm_offset_t	cpu_int_stack_top;
	rtclock_timer_t	rtclock_timer;		/* event timer (etimer.c) */
	uint64_t	rtcPop;			/* deadline last programmed */
	void		*cpu_chud;
	void		*cpu_console_buf;
	boolean_t	cpu_boot_complete;
	volatile boolean_t cpu_tlb_invalid;
};

extern struct cpu_data	cpu_data_master;

/*
 * Per-CPU data of the running CPU. Before thread_bootstrap() there is no
 * current thread, and the bootstrap code still needs the block; after it,
 * each thread carries its CPU pointer in machine.CpuDatap.
 */
static inline struct cpu_data *
arm_cpu_datap(void)
{
	thread_t t = current_thread();

	if (t != THREAD_NULL && t->machine.CpuDatap != (struct cpu_data *)0)
		return t->machine.CpuDatap;
	return &cpu_data_master;
}

#endif	/* MACH_KERNEL_PRIVATE */

#endif	/* _ARM_CPU_DATA_INTERNAL_H_ */
