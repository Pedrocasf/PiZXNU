/*
 * Copyright (c) 2000 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: the ARM1176's VFPv2 registers, for user threads only (the kernel
 * is built with -msoft-float).
 *
 * The registers are loaded on demand. FPEXC.EN is off when a thread is
 * switched in, so its first VFP instruction is undefined; arm_vfp_fault()
 * then loads machine.uvfp and turns VFP on. arm_vfp_save() does the reverse,
 * at a context switch and before anything reads or replaces machine.uvfp.
 * So EN on means: the registers belong to the current thread, and are newer
 * than its uvfp.
 */

#include <mach/mach_types.h>
#include <kern/thread.h>
#include <arm/machine_routines.h>
#include <arm/proc_reg.h>
#include <arm/thread.h>
#include <arm/vfp.h>

#define FPEXC_EX	(1u << 31)	/* an instruction needs software help */
#define FPEXC_EN	(1u << 30)
/*
 * RunFast mode: flush to zero and default NaN. The VFP11 then never needs
 * software help. It is Darwin's default on ARM.
 */
#define FPSCR_DEFAULT	0x03000000u

static inline uint32_t
read_fpexc(void)
{
	uint32_t v;

	__asm__ volatile("mrc p10, 7, %0, c8, c0, 0" : "=r"(v));
	return v;
}

static inline void
write_fpexc(uint32_t v)
{
	__asm__ volatile("mcr p10, 7, %0, c8, c0, 0" :: "r"(v) : "memory");
}

void
arm_vfp_init(void)
{
	uint32_t v;

	/* CPACR: full access to coprocessors 10 and 11. */
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 2" : "=r"(v));
	v |= 0xFu << 20;
	__asm__ volatile("mcr p15, 0, %0, c1, c0, 2" :: "r"(v) : "memory");
	arm_isb();
	write_fpexc(0);
}

/* Moves the thread's VFP state from the registers, if there, to uvfp. */
void
arm_vfp_save(thread_t thread)
{
	struct arm_vfpsaved_state *vs = &thread->machine.uvfp;
	boolean_t s;

	if (thread != current_thread())
		return;
	s = ml_set_interrupts_enabled(FALSE);
	if (read_fpexc() & FPEXC_EN) {
		/* Drop a pending exception, or the store would take it. */
		write_fpexc(FPEXC_EN);
		__asm__ volatile("mrc p10, 7, %0, c1, c0, 0" : "=r"(vs->fpscr));
		__asm__ volatile("stc p11, c0, [%0], {32}" :: "r"(vs->r) : "memory");
		write_fpexc(0);
	}
	(void)ml_set_interrupts_enabled(s);
}

/* Resets the thread to a fresh VFP state. */
void
arm_vfp_discard(thread_t thread)
{
	arm_vfp_save(thread);
	bzero(&thread->machine.uvfp, sizeof(thread->machine.uvfp));
	thread->machine.vfp_valid = FALSE;
}

/*
 * The current thread took an undefined instruction in user mode. Returns
 * TRUE if VFP was off: it is on now, and the instruction has to be retried.
 */
boolean_t
arm_vfp_fault(void)
{
	thread_t thread = current_thread();
	struct arm_vfpsaved_state *vs = &thread->machine.uvfp;
	boolean_t s, was_off;

	s = ml_set_interrupts_enabled(FALSE);
	was_off = (read_fpexc() & FPEXC_EN) == 0;
	if (was_off) {
		if (!thread->machine.vfp_valid) {
			bzero(vs, sizeof(*vs));
			vs->fpscr = FPSCR_DEFAULT;
			thread->machine.vfp_valid = TRUE;
		}
		write_fpexc(FPEXC_EN);
		__asm__ volatile("ldc p11, c0, [%0], {32}" :: "r"(vs->r) : "memory");
		__asm__ volatile("mcr p10, 7, %0, c1, c0, 0" :: "r"(vs->fpscr) : "memory");
	}
	(void)ml_set_interrupts_enabled(s);
	return was_off;
}

/* TRUE if the undefined instruction was a VFP exception. */
boolean_t
arm_vfp_exception(void)
{
	uint32_t v = read_fpexc();

	if ((v & (FPEXC_EN | FPEXC_EX)) != (FPEXC_EN | FPEXC_EX))
		return FALSE;
	write_fpexc(FPEXC_EN);
	return TRUE;
}
