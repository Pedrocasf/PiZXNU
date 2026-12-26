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
 * PiZXNU: BSD system calls on ARM.
 *
 * iOS's ABI: svc #0x80 with the number in r12 and the arguments in r0-r6.
 * libsyscall's stubs push r4-r6 and r8 before loading r4-r6 from the
 * caller's stack arguments, so word 7 onwards is at sp + 28. Number 0 is
 * syscall(2): the real number is in r0 and the arguments start at r1. The
 * result comes back in r0/r1, or errno in r0 with the carry flag set.
 */

#include <mach/mach_types.h>
#include <mach/exception.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <kern/assert.h>
#include <kern/debug.h>
#include <kern/sched_prim.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc_internal.h>
#include <sys/user.h>
#include <sys/errno.h>
#include <sys/kauth.h>
#include <sys/kdebug.h>
#include <sys/sysent.h>
#include <sys/sysproto.h>
#include <sys/vm.h>
#include <security/audit/audit.h>
#if CONFIG_MACF
#include <security/mac_framework.h>
#endif
#include <arm/thread.h>

#define PSR_CARRY	(1u << 29)
#define PSR_THUMB	(1u << 5)
#define SYSCALL_REGS	7		/* argument words in r0-r6 */

extern void	throttle_lowpri_io(boolean_t);

/*
 * Boot argument systrace: 1 logs system calls and exceptions of user
 * programs to the serial port, 2 Mach traps too. tools/systrace.py adds the
 * names. osfmk/arm/bsd_arm.c has the rest.
 */
extern int	arm_systrace_on(int);
extern void	arm_trace_stack(const char *, arm_saved_state_t *);

static void
trace_enter(proc_t p, unsigned int code, const uint32_t *args, uint32_t lr)
{
	char path[128];
	size_t len;
	uint32_t addr = 0;

	switch (code) {
	case 5: case 9: case 10: case 12: case 33: case 34: case 56: case 57:
	case 58: case 59: case 128: case 136: case 137: case 157: case 188:
	case 190: case 191: case 220: case 226: case 234: case 338: case 340:
	case 345: case 398: case 15: case 16:
		addr = args[0];
		break;
	case 167: case 244:
		addr = args[1];
		break;
	}
	path[0] = 0;
	if ((code == 4 || code == 397) && args[2] != 0) {	/* write */
		len = MIN(args[2], sizeof(path) - 1);
		if (copyin((user_addr_t)args[1], path, len))
			len = 0;
		path[len] = 0;
	}
	if (addr != 0 && copyinstr((user_addr_t)addr, path, sizeof(path), &len))
		path[sizeof(path) - 1] = 0;
	kprintf("SC> %d.%x %u %x %x %x %x %x %x lr %x %s\n", p->p_pid,
	    (unsigned int)current_thread() & 0xffffff, code, args[0], args[1],
	    args[2], args[3], args[4], args[5], lr,
	    path);
}

static struct sysent *
syscall_entry(const arm_saved_state_t *state, unsigned int *codep)
{
	/* r12 is not changed by the kernel, but r0 is once a result is set. */
	unsigned int code = state->r[12] ? state->r[12] : state->r[0];

	*codep = code;
	return (code >= NUM_SYSENT) ? &sysent[63] : &sysent[code];
}

/* Reads the argument words into args; returns an errno. */
static int
syscall_get_args(const arm_saved_state_t *state, const struct sysent *callp,
    uint32_t *args)
{
	unsigned int first = state->r[12] ? 0 : 1;
	unsigned int words = callp->sy_arg_bytes / sizeof(uint32_t);
	unsigned int in_regs = SYSCALL_REGS - first, i;

	for (i = 0; i < words && i < in_regs; i++)
		args[i] = state->r[first + i];
	if (words <= in_regs)
		return 0;
	return copyin((user_addr_t)state->sp + SYSCALL_REGS * sizeof(uint32_t),
	    &args[in_regs], (words - in_regs) * sizeof(uint32_t));
}

/* The common end of a system call: sets the user registers. */
static void
syscall_finish(arm_saved_state_t *state, struct uthread *ut, proc_t p,
    unsigned int code, int error)
{
	if (error == ERESTART) {
		/* Back up to the svc to execute it again. */
		state->pc -= (state->cpsr & PSR_THUMB) ? 2 : 4;
	} else if (error != EJUSTRETURN) {
		if (error) {
			state->r[0] = (uint32_t)error;
			state->cpsr |= PSR_CARRY;
		} else {
			state->r[0] = (uint32_t)ut->uu_rval[0];
			state->r[1] = (uint32_t)ut->uu_rval[1];
			state->cpsr &= ~PSR_CARRY;
		}
	}

	if (arm_systrace_on(1))
		kprintf("SC< %d.%x %u err %d ret %x %x\n", p ? p->p_pid : -1,
		    (unsigned int)current_thread() & 0xffffff, code, error,
		    ut->uu_rval[0], ut->uu_rval[1]);

	ut->uu_flag &= ~UT_NOTCANCELPT;
#if DEBUG
	syscall_exit_funnelcheck();
#endif
	if (ut->uu_lowpri_window)
		throttle_lowpri_io(TRUE);
	if (code != 180)
		KERNEL_DEBUG_CONSTANT(BSDDBG_CODE(DBG_BSD_EXCP_SC, code) | DBG_FUNC_END,
		    error, ut->uu_rval[0], ut->uu_rval[1], p ? p->p_pid : 0, 0);
}

void
unix_syscall(arm_saved_state_t *state)
{
	thread_t thread = current_thread();
	struct uthread *ut = get_bsdthread_info(thread);
	struct sysent *callp;
	unsigned int code;
	proc_t p;
	int error;

	/* After vfork() the thread runs for the child, not for its task. */
	if (!(ut->uu_flag & UT_VFORK))
		p = (proc_t)get_bsdtask_info(current_task());
	else
		p = current_proc();
	if (p == NULL) {
		state->r[0] = EPERM;
		state->cpsr |= PSR_CARRY;
		task_terminate_internal(current_task());
		thread_exception_return();
		/*NOTREACHED*/
	}

	callp = syscall_entry(state, &code);
	assert(callp->sy_arg_bytes <= sizeof(ut->uu_arg));
	error = syscall_get_args(state, callp, (uint32_t *)ut->uu_arg);
	if (error) {
		state->r[0] = (uint32_t)error;
		state->cpsr |= PSR_CARRY;
		thread_exception_return();
		/*NOTREACHED*/
	}
	if (arm_systrace_on(1)) {
		trace_enter(p, code, (uint32_t *)ut->uu_arg, state->lr);
		if (code == 37 || code == 328)	/* kill, __pthread_kill */
			arm_trace_stack("SC!", state);
	}
	if (code != 180) {
		uint32_t *ip = (uint32_t *)ut->uu_arg;

		KERNEL_DEBUG_CONSTANT(BSDDBG_CODE(DBG_BSD_EXCP_SC, code) | DBG_FUNC_START,
		    ip[0], ip[1], ip[2], ip[3], 0);
	}
	if (callp->sy_arg_bytes != 0 && callp->sy_arg_munge32 != NULL)
		(*callp->sy_arg_munge32)(NULL, ut->uu_arg);

	kauth_cred_uthread_update(ut, p);

	ut->uu_rval[0] = 0;
	ut->uu_rval[1] = (int)state->r[1];
	ut->uu_flag |= UT_NOTCANCELPT;

	AUDIT_SYSCALL_ENTER(code, p, ut);
	error = (*callp->sy_call)(p, ut->uu_arg, &ut->uu_rval[0]);
	AUDIT_SYSCALL_EXIT(code, p, ut, error);
#if CONFIG_MACF
	mac_thread_userret(code, error, thread);
#endif

	syscall_finish(state, ut, p, code, error);
	thread_exception_return();
	/*NOTREACHED*/
}

/* The end of a system call that blocked with a continuation. */
void
unix_syscall_return(int error)
{
	thread_t thread = current_thread();
	arm_saved_state_t *state = get_user_regs(thread);
	struct uthread *ut = get_bsdthread_info(thread);
	proc_t p = current_proc();
	unsigned int code;

	(void)syscall_entry(state, &code);
	AUDIT_SYSCALL_EXIT(code, p, ut, error);
	syscall_finish(state, ut, p, code, error);
	thread_exception_return();
	/*NOTREACHED*/
}
