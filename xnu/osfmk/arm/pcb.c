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
 * PiZXNU: ARM threads, kernel stacks and the ARM thread state flavors.
 *
 * Context switch, stack attach/detach/handoff and call_continuation are
 * here (the actual register switch is cswitch.s). The saved user state
 * lives in machine.uss; machine.upcb points at it for user threads and is
 * NULL for kernel threads. The FPU is not used lazily yet: VFP state is
 * saved in machine.uvfp when user software sets it, but is not switched
 * until the VFP support arrives.
 */

#include <mach/mach_types.h>
#include <mach/boolean.h>
#include <mach/kern_return.h>
#include <mach/thread_status.h>
#include <mach/arm/thread_status.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <kern/processor.h>
#include <kern/lock.h>
#include <kern/spl.h>
#include <kern/kalloc.h>
#include <kern/misc_protos.h>
#include <kern/assert.h>
#include <kern/debug.h>
#include <kern/sched_prim.h>
#include <vm/vm_map.h>
#include <vm/pmap.h>

#include <arm/thread.h>
#include <arm/cpu_data.h>
#include <arm/cpu_data_internal.h>
#include <arm/pmap.h>
#include <arm/machine_routines.h>
#include <arm/vmparam.h>
#include <arm/vfp.h>

/* The user-mode CPSR value: ARM state, no interrupts masked. */
#define ARM_USER_CPSR_DEFAULT	0x10

/*
 * What user mode may choose in its CPSR: the NZCVQ and GE flags and Thumb
 * state. The rest (mode, interrupt masks, endianness, Jazelle) is ours: the
 * return to user mode loads this value into SPSR, so an unfiltered one would
 * let a caller of thread_set_state() run in a privileged mode.
 */
#define ARM_CPSR_THUMB		0x20
#define ARM_USER_CPSR_MASK	(0xF8000000u | 0x000F0000u | ARM_CPSR_THUMB)
#define ARM_USER_CPSR(v)	(((v) & ARM_USER_CPSR_MASK) | ARM_USER_CPSR_DEFAULT)

extern thread_t	arm_switch_context(thread_t old, thread_continue_t continuation,
		    thread_t new);
extern void	arm_load_context(thread_t new);

unsigned int _MachineStateCount[] = {
	[THREAD_STATE_FLAVOR_LIST] = 0,
	[ARM_THREAD_STATE] = ARM_THREAD_STATE_COUNT,
	[ARM_VFP_STATE] = ARM_VFP_STATE_COUNT,
	[ARM_EXCEPTION_STATE] = ARM_EXCEPTION_STATE_COUNT,
	[ARM_DEBUG_STATE] = ARM_DEBUG_STATE_COUNT,
	[THREAD_STATE_NONE] = 0,
	[ARM_THREAD_STATE64] = 0,
	[ARM_EXCEPTION_STATE64] = 0,
	[8] = 0,
	[ARM_THREAD_STATE32] = ARM_THREAD_STATE32_COUNT,
	/* Every flavor VALID_THREAD_STATE_FLAVOR() lets exception.c index with. */
	[ARM_NEON_STATE64] = 0,
};

/* ---- user state pointers ---- */

struct arm_saved_state *
find_user_regs(thread_t thread)
{
	return thread->machine.upcb;
}

struct arm_saved_state *
get_user_regs(thread_t thread)
{
	if (thread->machine.upcb == NULL)
		thread->machine.upcb = &thread->machine.uss;
	return thread->machine.upcb;
}

struct arm_vfpsaved_state *
find_user_vfp(thread_t thread)
{
	arm_vfp_save(thread);
	return (thread->machine.upcb != NULL) ? &thread->machine.uvfp : NULL;
}

/* ---- thread creation and destruction ---- */

kern_return_t
machine_thread_create(thread_t thread, task_t task)
{
	thread->machine.CpuDatap = &cpu_data_master;
	thread->machine.preemption_count = 0;
	thread->machine.kstackptr = 0;
	thread->machine.vfp_valid = FALSE;
	bzero(&thread->machine.uss, sizeof(thread->machine.uss));
	bzero(&thread->machine.uvfp, sizeof(thread->machine.uvfp));
	thread->machine.uss.cpsr = ARM_USER_CPSR_DEFAULT;
#ifdef MACH_BSD
	thread->machine.cthread_self = 0;
	thread->machine.cthread_data = 0;
#endif
	thread->machine.upcb = (task != kernel_task) ?
	    &thread->machine.uss : NULL;
	return KERN_SUCCESS;
}

void
machine_thread_init(void)
{
}

void
machine_thread_destroy(thread_t thread)
{
	(void)thread;
}

void
machine_thread_terminate_self(void)
{
}

kern_return_t
machine_thread_state_initialize(thread_t thread)
{
	bzero(&thread->machine.uss, sizeof(thread->machine.uss));
	arm_vfp_discard(thread);
	thread->machine.uss.cpsr = ARM_USER_CPSR_DEFAULT;
	if (thread->task != kernel_task)
		thread->machine.upcb = &thread->machine.uss;
	return KERN_SUCCESS;
}

void
machine_thread_switch_addrmode(thread_t thread)
{
	(void)thread;
}

/* ---- thread state get/set ---- */

kern_return_t
machine_thread_get_state(thread_t thread, thread_flavor_t flavor,
    thread_state_t tstate, mach_msg_type_number_t *count)
{
	arm_saved_state_t *state = find_user_regs(thread);

	if (state == NULL)
		state = &thread->machine.uss;

	switch (flavor) {
	case THREAD_STATE_FLAVOR_LIST:
		if (*count < 3)
			return KERN_INVALID_ARGUMENT;
		tstate[0] = ARM_THREAD_STATE;
		tstate[1] = ARM_VFP_STATE;
		tstate[2] = ARM_EXCEPTION_STATE;
		*count = 3;
		return KERN_SUCCESS;

	case ARM_THREAD_STATE:
	case ARM_THREAD_STATE32: {
		arm_thread_state_t *ts;

		if (*count < ARM_THREAD_STATE_COUNT)
			return KERN_INVALID_ARGUMENT;
		ts = (arm_thread_state_t *)tstate;
		bcopy(state->r, ts->r, sizeof(ts->r));
		ts->sp = state->sp;
		ts->lr = state->lr;
		ts->pc = state->pc;
		ts->cpsr = state->cpsr;
		*count = ARM_THREAD_STATE_COUNT;
		return KERN_SUCCESS;
	}

	case ARM_VFP_STATE: {
		arm_vfp_state_t *vs;
		unsigned int i;

		if (*count < ARM_VFP_STATE_COUNT)
			return KERN_INVALID_ARGUMENT;
		vs = (arm_vfp_state_t *)tstate;
		bzero(vs, sizeof(*vs));
		arm_vfp_save(thread);
		if (thread->machine.vfp_valid) {
			for (i = 0; i < 32; i++)
				vs->r[i] = thread->machine.uvfp.r[i];
			vs->fpscr = thread->machine.uvfp.fpscr;
		}
		*count = ARM_VFP_STATE_COUNT;
		return KERN_SUCCESS;
	}

	case ARM_EXCEPTION_STATE: {
		arm_exception_state_t *es;

		if (*count < ARM_EXCEPTION_STATE_COUNT)
			return KERN_INVALID_ARGUMENT;
		es = (arm_exception_state_t *)tstate;
		es->exception = state->exception;
		es->fsr = state->fsr;
		es->far = state->far;
		*count = ARM_EXCEPTION_STATE_COUNT;
		return KERN_SUCCESS;
	}

	case THREAD_STATE_NONE:
		*count = 0;
		return KERN_SUCCESS;

	default:
		return KERN_INVALID_ARGUMENT;
	}
}

kern_return_t
machine_thread_set_state(thread_t thread, thread_flavor_t flavor,
    thread_state_t tstate, mach_msg_type_number_t count)
{
	arm_saved_state_t *state = find_user_regs(thread);

	if (state == NULL)
		state = &thread->machine.uss;

	switch (flavor) {
	case ARM_THREAD_STATE:
	case ARM_THREAD_STATE32: {
		arm_thread_state_t *ts;

		if (count < ARM_THREAD_STATE_COUNT)
			return KERN_INVALID_ARGUMENT;
		ts = (arm_thread_state_t *)tstate;
		bcopy(ts->r, state->r, sizeof(ts->r));
		state->sp = ts->sp;
		state->lr = ts->lr;
		state->pc = ts->pc;
		state->cpsr = ARM_USER_CPSR(ts->cpsr);
		return KERN_SUCCESS;
	}

	case ARM_VFP_STATE: {
		arm_vfp_state_t *vs;
		unsigned int i;

		if (count < ARM_VFP_STATE_COUNT)
			return KERN_INVALID_ARGUMENT;
		vs = (arm_vfp_state_t *)tstate;
		arm_vfp_save(thread);
		for (i = 0; i < 32; i++)
			thread->machine.uvfp.r[i] = vs->r[i];
		thread->machine.uvfp.fpscr = vs->fpscr;
		thread->machine.vfp_valid = TRUE;
		return KERN_SUCCESS;
	}

	case ARM_EXCEPTION_STATE: {
		arm_exception_state_t *es;

		if (count < ARM_EXCEPTION_STATE_COUNT)
			return KERN_INVALID_ARGUMENT;
		es = (arm_exception_state_t *)tstate;
		state->exception = es->exception;
		state->fsr = es->fsr;
		state->far = es->far;
		return KERN_SUCCESS;
	}

	default:
		return KERN_INVALID_ARGUMENT;
	}
}

kern_return_t
machine_thread_dup(thread_t self, thread_t target)
{
	arm_saved_state_t *src = find_user_regs(self);
	arm_saved_state_t *dst = get_user_regs(target);

	if (src == NULL)
		return KERN_FAILURE;
	bcopy(src, dst, sizeof(*src));
	arm_vfp_save(self);
	arm_vfp_save(target);
	target->machine.uvfp = self->machine.uvfp;
	target->machine.vfp_valid = self->machine.vfp_valid;
#ifdef MACH_BSD
	target->machine.cthread_self = self->machine.cthread_self;
	target->machine.cthread_data = self->machine.cthread_data;
#endif
	return KERN_SUCCESS;
}

kern_return_t
machine_thread_inherit_taskwide(thread_t thread, task_t parent_task)
{
	/* No debug state is carried per task on ARM. */
	(void)thread;
	(void)parent_task;
	return KERN_SUCCESS;
}

kern_return_t
machine_task_get_state(task_t task, int flavor, thread_state_t state,
    mach_msg_type_number_t *state_count)
{
	(void)task;
	(void)flavor;
	(void)state;
	(void)state_count;
	return KERN_FAILURE;
}

kern_return_t
machine_task_set_state(task_t task, int flavor, thread_state_t state,
    mach_msg_type_number_t state_count)
{
	(void)task;
	(void)flavor;
	(void)state;
	(void)state_count;
	return KERN_FAILURE;
}

/* ---- activation context save/attach (vfork/fork) ---- */

struct arm_act_context {
	arm_saved_state_t	ss;
	arm_vfpsaved_state_t	fs;
	boolean_t		vfp_valid;
};

void *
act_thread_csave(void)
{
	thread_t thread = current_thread();
	struct arm_act_context *ctx;

	if (thread->machine.upcb == NULL)
		return NULL;
	ctx = (struct arm_act_context *)kalloc(sizeof(*ctx));
	if (ctx == NULL)
		return NULL;
	arm_vfp_save(thread);
	ctx->ss = *thread->machine.upcb;
	ctx->fs = thread->machine.uvfp;
	ctx->vfp_valid = thread->machine.vfp_valid;
	return ctx;
}

void
act_thread_catt(void *ctxp)
{
	struct arm_act_context *ctx = (struct arm_act_context *)ctxp;
	thread_t thread;

	if (ctx == NULL)
		return;
	thread = current_thread();
	if (thread->machine.upcb == NULL)
		thread->machine.upcb = &thread->machine.uss;
	arm_vfp_save(thread);
	*thread->machine.upcb = ctx->ss;
	thread->machine.uvfp = ctx->fs;
	thread->machine.vfp_valid = ctx->vfp_valid;
	kfree(ctx, sizeof(*ctx));
}

/* ---- kernel stacks and context switch ---- */

void
machine_stack_attach(thread_t thread, vm_offset_t stack)
{
	struct arm_kernel_saved_state *kss;

	assert(stack != 0);
	thread->kernel_stack = stack;
	thread->machine.kstackptr = STACK_IKS(stack);
	kss = (struct arm_kernel_saved_state *)thread->machine.kstackptr;
	bzero(kss->r, sizeof(kss->r));
	kss->sp = (uint32_t)thread->machine.kstackptr;
	kss->lr = (uint32_t)thread_continue;
}

vm_offset_t
machine_stack_detach(thread_t thread)
{
	vm_offset_t stack = thread->kernel_stack;

	thread->kernel_stack = 0;
	thread->machine.kstackptr = 0;
	return stack;
}

static void
machine_set_current_thread_locked(thread_t thread)
{
	set_current_thread(thread);
#ifdef MACH_BSD
	__asm__ volatile("mcr p15, 0, %0, c13, c0, 3" ::
	    "r"((uint32_t)thread->machine.cthread_self) : "memory");
#endif
}

void
machine_set_current_thread(thread_t thread)
{
	/*
	 * Real threads get CpuDatap in machine_thread_create(). init_thread,
	 * which thread_bootstrap() installs before any thread exists, does
	 * not, so set it here too. There is one CPU for now.
	 */
	thread->machine.CpuDatap = &cpu_data_master;
	machine_set_current_thread_locked(thread);
}

void
machine_stack_handoff(thread_t old, thread_t new)
{
	vm_offset_t stack = old->kernel_stack;

	assert(stack != 0);
	assert(old != new);
	arm_vfp_save(old);
	if (stack == old->reserved_stack) {
		assert(new->reserved_stack);
		old->reserved_stack = new->reserved_stack;
		new->reserved_stack = stack;
	}
	old->kernel_stack = 0;
	new->kernel_stack = stack;
	new->machine.kstackptr = old->machine.kstackptr;
	old->machine.kstackptr = 0;

	if (new->map->pmap != old->map->pmap)
		pmap_switch(new->map->pmap);
	machine_set_current_thread_locked(new);
}

thread_t
machine_switch_context(thread_t old, thread_continue_t continuation,
    thread_t new)
{
	if (old == new)
		panic("machine_switch_context: old == new (%p)", old);
	arm_vfp_save(old);

	if (new->map->pmap != old->map->pmap)
		pmap_switch(new->map->pmap);

	return arm_switch_context(old, continuation, new);
}

void
machine_load_context(thread_t thread)
{
	pmap_switch(thread->map->pmap);
	arm_load_context(thread);
	/*NOTREACHED*/
}

/* ---- machine trace (no KDP stack walker yet) ---- */

int
machine_trace_thread(thread_t thread, char *tracepos, char *tracebound,
    int nframes, boolean_t user_p)
{
	(void)thread;
	(void)tracepos;
	(void)tracebound;
	(void)nframes;
	(void)user_p;
	return 0;
}

int
machine_trace_thread64(thread_t thread, char *tracepos, char *tracebound,
    int nframes, boolean_t user_p)
{
	return machine_trace_thread(thread, tracepos, tracebound, nframes,
	    user_p);
}

/* ---- BSD thread helpers ---- */

void
thread_setuserstack(thread_t thread, mach_vm_offset_t user_stack)
{
	arm_saved_state_t *state = get_user_regs(thread);

	state->sp = (uint32_t)user_stack;
}

uint64_t
thread_adjuserstack(thread_t thread, int adjust)
{
	arm_saved_state_t *state = get_user_regs(thread);

	state->sp += adjust;
	return state->sp;
}

void
thread_setentrypoint(thread_t thread, mach_vm_offset_t entry)
{
	arm_saved_state_t *state = get_user_regs(thread);

	state->pc = (uint32_t)entry;
}

kern_return_t
thread_setsinglestep(thread_t thread, int on)
{
	/* ARMv6 has no single-step PSR bit; debuggers use breakpoints. */
	(void)thread;
	(void)on;
	return KERN_FAILURE;
}

void
thread_set_child(thread_t child, int pid)
{
	arm_saved_state_t *state = get_user_regs(child);

	if (state == NULL)
		return;
	state->r[0] = (uint32_t)pid;
	state->r[1] = 1;			/* child */
	state->cpsr &= ~(1u << 29);		/* clear carry (no error) */
}

void
thread_set_parent(thread_t parent, int pid)
{
	arm_saved_state_t *state = get_user_regs(parent);

	if (state == NULL)
		return;
	state->r[0] = (uint32_t)pid;
	state->r[1] = 0;			/* parent */
	state->cpsr &= ~(1u << 29);
}

void
thread_set_cthreadself(thread_t thread, uint64_t pself, int isLP64)
{
	(void)isLP64;
#ifdef MACH_BSD
	thread->machine.cthread_self = pself;
	if (thread == current_thread()) {
		__asm__ volatile("mcr p15, 0, %0, c13, c0, 3" ::
		    "r"((uint32_t)pself) : "memory");
	}
#endif
}

void
thread_set_wq_state32(thread_t thread, thread_state_t tstate)
{
	arm_thread_state_t *state = (arm_thread_state_t *)tstate;
	arm_saved_state_t *saved = get_user_regs(thread);
	thread_t curth = current_thread();
	spl_t s = 0;

	if (curth != thread) {
		s = splsched();
		thread_lock(thread);
	}
	bcopy(state->r, saved->r, sizeof(saved->r));
	saved->sp = state->sp;
	saved->lr = state->lr;
	/* pc is a function pointer: bit 0 selects Thumb state. */
	saved->pc = state->pc & ~1u;
	saved->cpsr = ARM_USER_CPSR_DEFAULT |
	    ((state->pc & 1) ? ARM_CPSR_THUMB : 0);
	saved->exception = 0;
	saved->fsr = 0;
	saved->far = 0;
	if (curth != thread) {
		thread_unlock(thread);
		splx(s);
	}
}

kern_return_t
thread_userstack(thread_t thread, int flavor, thread_state_t tstate,
    unsigned int count, mach_vm_offset_t *user_stack, int *customstack)
{
	(void)thread;
	switch (flavor) {
	case ARM_THREAD_STATE:
	case ARM_THREAD_STATE32: {
		arm_thread_state_t *ts = (arm_thread_state_t *)tstate;

		if (count < ARM_THREAD_STATE_COUNT)
			return KERN_INVALID_ARGUMENT;

		if (customstack)
			*customstack = (ts->sp != 0);
		*user_stack = ts->sp ? ts->sp : USRSTACK;
		return KERN_SUCCESS;
	}
	default:
		return KERN_INVALID_ARGUMENT;
	}
}

kern_return_t
thread_entrypoint(thread_t thread, int flavor, thread_state_t tstate,
    unsigned int count, mach_vm_offset_t *entry_point)
{
	(void)thread;
	switch (flavor) {
	case ARM_THREAD_STATE:
	case ARM_THREAD_STATE32: {
		arm_thread_state_t *ts = (arm_thread_state_t *)tstate;

		if (count < ARM_THREAD_STATE_COUNT)
			return KERN_INVALID_ARGUMENT;

		*entry_point = ts->pc;
		return KERN_SUCCESS;
	}
	default:
		return KERN_INVALID_ARGUMENT;
	}
}

user_addr_t
get_useraddr(void)
{
	arm_saved_state_t *state = find_user_regs(current_thread());

	if (state == NULL)
		return 0;
	return state->pc;
}
