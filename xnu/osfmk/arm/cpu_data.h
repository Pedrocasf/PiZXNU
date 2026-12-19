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
 * PiZXNU: ARM current_thread() and the preemption interface that
 * kern/cpu_data.h expects from <machine/cpu_data.h>. struct cpu_data itself
 * is private to osfmk/arm (cpu_data_internal.h).
 */
#ifndef	_ARM_CPU_DATA_H_
#define _ARM_CPU_DATA_H_

#ifdef	MACH_KERNEL_PRIVATE

#include <mach/mach_types.h>
#include <machine/thread.h>

/* The current thread is kept in TPIDRPRW (CP15 c13, c0, 4). */
static inline thread_t
current_thread_fast(void)
{
	thread_t result;
	__asm__ volatile("mrc p15, 0, %0, c13, c0, 4" : "=r"(result));
	return result;
}

static inline void
set_current_thread(thread_t thread)
{
	__asm__ volatile("mcr p15, 0, %0, c13, c0, 4" :: "r"(thread) : "memory");
}

#define current_thread()	current_thread_fast()

#define	getCpuDatap()		(current_thread()->machine.CpuDatap)

extern int			get_preemption_level(void);
extern void			_enable_preemption_no_check(void);

#define enable_preemption_no_check()		_enable_preemption_no_check()
#define mp_disable_preemption()			_disable_preemption()
#define mp_enable_preemption()			_enable_preemption()
#define mp_enable_preemption_no_check()		_enable_preemption_no_check()

#endif	/* MACH_KERNEL_PRIVATE */

#endif	/* _ARM_CPU_DATA_H_ */
