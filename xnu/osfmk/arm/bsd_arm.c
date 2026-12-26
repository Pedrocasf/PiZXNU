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
 * PiZXNU: Mach traps and machine-dependent calls on ARM.
 *
 * Both use svc #0x80. A Mach trap has a negative number in r12, up to seven
 * argument words in r0-r6 and the eighth in r8 (<mach/arm/syscall_sw.h>),
 * and returns its result in r0. Number 0x80000000 is a machine-dependent
 * call: r3 says which.
 */

#include <mach_debug.h>

#include <mach/mach_types.h>
#include <mach/exception.h>
#include <mach/mach_traps.h>
#include <kern/assert.h>
#include <kern/clock.h>
#include <kern/exception.h>
#include <kern/kalloc.h>
#include <kern/syscall_sw.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <sys/kdebug.h>

#include <arm/machine_routines.h>
#include <arm/thread.h>
#include <arm/trap.h>

typedef kern_return_t (*mach_call_t)(void *);

extern void	mach_kauth_cred_uthread_update(void);
extern void	throttle_lowpri_io(boolean_t);
extern void	thread_set_cthreadself(thread_t, uint64_t, int);

#define MACH_TRAP_MAX_ARGS	8

int	arm_systrace;		/* boot argument; see bsd/dev/arm/systemcalls.c */
char	arm_systrace_name[17];	/* boot argument: only programs of this name */
extern int	arm_systrace_on(int);
extern void	proc_selfname(char *, int);
extern int	proc_selfpid(void);
extern int	copyin(const user_addr_t, char *, vm_size_t);
extern void	arm_trace_stack(const char *, arm_saved_state_t *);

/* Whether to log the current process at this level. */
int
arm_systrace_on(int level)
{
	char name[sizeof(arm_systrace_name)];

	if (arm_systrace < level)
		return 0;
	if (arm_systrace_name[0] == '\0')
		return 1;
	name[0] = '\0';
	proc_selfname(name, sizeof(name));
	return strncmp(name, arm_systrace_name, sizeof(name)) == 0;
}

/* Logs the user's call chain: r7 points to the caller's r7 and lr. */
void
arm_trace_stack(const char *tag, arm_saved_state_t *state)
{
	uint32_t frame[2], fp = state->r[7];
	int depth;

	kprintf("%s %d.%x stack %x %x", tag, proc_selfpid(),
	    (unsigned int)current_thread() & 0xffffff, state->pc, state->lr);
	for (depth = 0; depth < 24 && fp != 0 && (fp & 3) == 0; depth++) {
		if (copyin((user_addr_t)fp, (char *)frame, sizeof(frame)) != 0)
			break;
		kprintf(" %x", frame[1]);
		if (frame[0] <= fp)
			break;
		fp = frame[0];
	}
	kprintf("\n");
}

/* Raises a Mach exception for the current user thread; does not return. */
void
arm_user_exception(int exc, mach_exception_code_t code,
    mach_exception_subcode_t subcode)
{
	mach_exception_data_type_t codes[EXCEPTION_CODE_MAX];

	if (arm_systrace_on(1)) {
		arm_saved_state_t *state = get_user_regs(current_thread());

		kprintf("SC! %d.%x exception %d code %llx %llx pc %x lr %x sp %x r0 %x r1 %x\n",
		    proc_selfpid(), (unsigned int)current_thread() & 0xffffff,
		    exc, code, subcode, state->pc, state->lr, state->sp,
		    state->r[0], state->r[1]);
		arm_trace_stack("SC!", state);
	}

	codes[0] = code;
	codes[1] = subcode;
	exception_triage(exc, codes, 2);
	/*NOTREACHED*/
}

void
mach_call_munger(arm_saved_state_t *state)
{
	uint64_t args[MACH_TRAP_MAX_ARGS + 1];
	uint32_t *words = (uint32_t *)args;
	int number = -(int)state->r[12];
	mach_trap_t *trap;
	mach_call_t call;
	kern_return_t ret;
	int i;

	/* mach_absolute_time(), which has no entry in the table. */
	if (number == 3) {
		uint64_t now = mach_absolute_time();

		state->r[0] = (uint32_t)now;
		state->r[1] = (uint32_t)(now >> 32);
		return;
	}

	if (number < 0 || number >= mach_trap_count)
		arm_user_exception(EXC_SYSCALL, number, 1);
	trap = &mach_trap_table[number];
	call = (mach_call_t)trap->mach_trap_function;
	if (call == (mach_call_t)kern_invalid)
		arm_user_exception(EXC_SYSCALL, number, 1);

	/* mach_trap_arg_count counts 32-bit words, not arguments. */
	assert(trap->mach_trap_arg_count <= MACH_TRAP_MAX_ARGS);
	bzero(args, sizeof(args));
	for (i = 0; i < trap->mach_trap_arg_count; i++)
		words[i] = state->r[i < 7 ? i : 8];
	if (trap->mach_trap_arg_munge32 != NULL)
		(*trap->mach_trap_arg_munge32)(NULL, args);

	if (arm_systrace_on(2))
		kprintf("MT> %d.%x %d %x %x %x %x %x %x\n", proc_selfpid(),
		    (unsigned int)current_thread() & 0xffffff, number,
		    state->r[0], state->r[1], state->r[2], state->r[3],
		    state->r[4], state->r[5]);

	mach_kauth_cred_uthread_update();
	KERNEL_DEBUG_CONSTANT(MACHDBG_CODE(DBG_MACH_EXCP_SC, number) | DBG_FUNC_START,
	    (int)args[0], (int)args[1], (int)args[2], (int)args[3], 0);
	ret = (*call)(args);
	KERNEL_DEBUG_CONSTANT(MACHDBG_CODE(DBG_MACH_EXCP_SC, number) | DBG_FUNC_END,
	    ret, 0, 0, 0, 0);

	if (arm_systrace_on(2))
		kprintf("MT< %d.%x %d %x\n", proc_selfpid(),
		    (unsigned int)current_thread() & 0xffffff, number, ret);

	state->r[0] = (uint32_t)ret;
	throttle_lowpri_io(TRUE);
	thread_exception_return();
	/*NOTREACHED*/
}

/* The machine-dependent calls, numbered in r3. */
#define MDEP_ICACHE_INVALIDATE	0	/* sys_icache_invalidate(r0, r1) */
#define MDEP_DCACHE_FLUSH	1	/* sys_dcache_flush(r0, r1) */
#define MDEP_SET_CTHREAD	2	/* pthread_set_self: r0 to TPIDRURO */
#define MDEP_GET_CTHREAD	3

void
machdep_call(arm_saved_state_t *state)
{
	thread_t thread = current_thread();

	switch (state->r[3]) {
	case MDEP_ICACHE_INVALIDATE:
		/*
		 * The whole caches, not the range: cache operations on a user
		 * address fault if its page is not mapped at this moment.
		 */
		arm_dcache_clean_all();
		arm_icache_inval_all();
		state->r[0] = 0;
		break;
	case MDEP_DCACHE_FLUSH:
		arm_dcache_clean_all();
		state->r[0] = 0;
		break;
	case MDEP_SET_CTHREAD:
		thread_set_cthreadself(thread, state->r[0], 0);
		state->r[0] = 0;
		break;
	case MDEP_GET_CTHREAD:
		state->r[0] = (uint32_t)thread->machine.cthread_self;
		break;
	default:
		arm_user_exception(EXC_SYSCALL, state->r[3], 1);
		/*NOTREACHED*/
	}
}
