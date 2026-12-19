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
 * PiZXNU: CPU data for the single ARM1176. The machine-independent
 * scheduler treats the one core as master_cpu 0; there are no slave CPUs,
 * so cpu_start() succeeds only for the boot CPU and nothing sends IPIs.
 */

#include <mach/mach_types.h>
#include <mach/machine.h>
#include <mach/processor_info.h>
#include <mach/kern_return.h>
#include <kern/cpu_number.h>
#include <kern/processor.h>
#include <kern/thread.h>
#include <kern/machine.h>
#include <kern/etimer.h>

#include <arm/cpu_data.h>
#include <arm/cpu_data_internal.h>
#include <arm/machine_cpu.h>
#include <arm/machine_routines.h>

struct cpu_data		cpu_data_master;

unsigned int		real_ncpus = 1;
unsigned int		max_ncpus = 1;
int			debug_task;

static struct processor	arm_processor0;

/* ---- bootstrap ---- */

void
cpu_bootstrap(void)
{
	cpu_data_master.cpu_number = 0;
	cpu_data_master.cpu_type = CPU_TYPE_ARM;
	cpu_data_master.cpu_subtype = CPU_SUBTYPE_ARM_V6;
	cpu_data_master.cpu_threadtype = CPU_THREADTYPE_NONE;
	queue_init(&cpu_data_master.rtclock_timer.queue);
	cpu_data_master.rtclock_timer.deadline = EndOfAllTime;
	cpu_data_master.rtclock_timer.is_set = FALSE;
	cpu_data_master.rtclock_timer.has_expired = FALSE;
	cpu_data_master.rtcPop = EndOfAllTime;
	cpu_data_master.cpu_running = FALSE;
	cpu_data_master.cpu_interrupt_level = 0;
	cpu_data_master.cpu_preemption_level = 0;
}

void
cpu_init(void)
{
	cpu_data_master.cpu_processor = (master_processor != PROCESSOR_NULL) ?
	    master_processor : &arm_processor0;
	cpu_data_master.cpu_running = TRUE;
	cpu_data_master.cpu_boot_complete = TRUE;
}

void
cpu_machine_init(void)
{
	ml_init_interrupt();
	cpu_data_master.cpu_boot_complete = TRUE;
}

/*
 * Starting another CPU is not possible on this part; the boot CPU path is
 * what processor_start() reaches for the master.
 */
kern_return_t
cpu_start(int cpu)
{
	if (cpu != 0)
		return KERN_FAILURE;

	cpu_machine_init();
	return KERN_SUCCESS;
}

void
cpu_exit_wait(int cpu)
{
	(void)cpu;
}

void
cpu_sleep(void)
{
	ml_set_interrupts_enabled(FALSE);
	for (;;)
		__asm__ volatile("mcr p15, 0, %0, c7, c0, 4" :: "r"(0) : "memory");
}

void
cpu_doshutdown(void)
{
	enable_preemption();
	processor_offline(current_processor());
}

/* ---- identity ---- */

int
cpu_number(void)
{
	return 0;
}

processor_t
current_processor(void)
{
	return (master_processor != PROCESSOR_NULL) ? master_processor :
	    &arm_processor0;
}

processor_t
cpu_to_processor(int cpu)
{
	return (cpu == 0) ? &arm_processor0 : PROCESSOR_NULL;
}

cpu_type_t
cpu_type(void)
{
	return CPU_TYPE_ARM;
}

cpu_subtype_t
cpu_subtype(void)
{
	return CPU_SUBTYPE_ARM_V6;
}

cpu_threadtype_t
cpu_threadtype(void)
{
	return CPU_THREADTYPE_NONE;
}

cpu_type_t
slot_type(int slot_num)
{
	return (slot_num == 0) ? CPU_TYPE_ARM : CPU_TYPE_ANY;
}

cpu_subtype_t
slot_subtype(int slot_num)
{
	return (slot_num == 0) ? CPU_SUBTYPE_ARM_V6 : CPU_SUBTYPE_MULTIPLE;
}

cpu_threadtype_t
slot_threadtype(int slot_num)
{
	return (slot_num == 0) ? CPU_THREADTYPE_NONE : CPU_THREADTYPE_NONE;
}

/* ---- host processor info ---- */

kern_return_t
cpu_info_count(processor_flavor_t flavor, unsigned int *count)
{
	(void)flavor;
	*count = 0;
	return KERN_INVALID_ARGUMENT;
}

kern_return_t
cpu_info(processor_flavor_t flavor, int slot_num, processor_info_t info,
    unsigned int *count)
{
	(void)flavor;
	(void)slot_num;
	(void)info;
	(void)count;
	return KERN_INVALID_ARGUMENT;
}

kern_return_t
cpu_control(int slot_num, processor_info_t info, unsigned int count)
{
	(void)slot_num;
	(void)info;
	(void)count;
	return KERN_FAILURE;
}

/*
 * kern/thread.h declares current_thread() as a function, and code built
 * outside the osfmk component (bsd, iokit) does not see the inline
 * definition in <machine/cpu_data.h>. Provide the out-of-line one.
 */
#undef current_thread
thread_t
current_thread(void)
{
	return current_thread_fast();
}
