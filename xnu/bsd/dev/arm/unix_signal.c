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
 * PiZXNU: ARM machine-dependent signal code.
 *
 * machine_exception maps the exceptions ux_exception() does not, or not fully.
 *
 * sendsig() makes a thread call a signal handler. It pushes a siginfo, a
 * ucontext and an mcontext with the interrupted state on the stack, and
 * enters the trampoline that sigaction() registered:
 *
 *	tramp(catcher r0, infostyle r1, sig r2, siginfo r3, ucontext [sp])
 *
 * The trampoline calls the handler and then sigreturn(ucontext, infostyle),
 * which puts the (perhaps changed) state back. The register assignment
 * follows the C prototype of _sigtramp; it is still to be checked against
 * iOS 4.2.1's libSystem.
 */

#include <mach/mach_types.h>
#include <mach/exception.h>
#include <kern/thread.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc_internal.h>
#include <sys/user.h>
#include <sys/sysproto.h>
#include <sys/signal.h>
#include <sys/signalvar.h>
#include <sys/errno.h>
#include <sys/ucontext.h>
#include <sys/wait.h>
#include <mach/thread_act.h>
#include <mach/thread_status.h>

boolean_t
machine_exception(int exception, mach_exception_code_t code,
    mach_exception_subcode_t subcode, int *unix_signal,
    mach_exception_code_t *unix_code)
{
	(void)subcode;
	switch (exception) {
	case EXC_SYSCALL:		/* no such Mach trap */
		*unix_signal = SIGSYS;
		*unix_code = code;
		return TRUE;
	case EXC_BAD_INSTRUCTION:
		*unix_signal = SIGILL;
		*unix_code = code;
		return TRUE;
	case EXC_ARITHMETIC:
		*unix_signal = SIGFPE;
		*unix_code = code;
		return TRUE;
	default:
		return FALSE;
	}
}

extern kern_return_t thread_getstatus(thread_t, int, thread_state_t,
    mach_msg_type_number_t *);
extern kern_return_t thread_setstatus(thread_t, int, thread_state_t,
    mach_msg_type_number_t);

#define UC_TRAD			1
#define UC_FLAVOR		30
#define UC_SET_ALT_STACK	0x40000000u
#define UC_RESET_ALT_STACK	0x80000000u

#define PSR_THUMB		(1u << 5)
#define SIG_STACK_ALIGN		16u

/* What the user stack holds while a handler runs, from sp upwards. */
struct sigframe32 {
	user32_addr_t		puctx;		/* the trampoline's fifth argument */
	uint32_t		pad[3];
	struct user_ucontext32	uctx;
	user32_siginfo_t	sinfo;
	struct mcontext32	mctx;
};

static void
fill_siginfo(proc_t p, struct uthread *ut, int sig, user32_siginfo_t *si,
    const struct mcontext32 *mctx)
{
	int status;

	si->si_signo = sig;
	si->si_addr = mctx->ss.pc;
	switch (sig) {
	case SIGILL:
		si->si_code = ILL_ILLOPC;
		break;
	case SIGFPE:
		si->si_code = FPE_NOOP;
		break;
	case SIGBUS:
		si->si_code = (ut->uu_code == EXC_ARM_DA_ALIGN) ?
		    BUS_ADRALN : BUS_ADRERR;
		si->si_addr = mctx->es.far;
		break;
	case SIGSEGV:
		si->si_code = (ut->uu_code == KERN_PROTECTION_FAILURE) ?
		    SEGV_ACCERR : SEGV_MAPERR;
		si->si_addr = mctx->es.far;
		break;
	case SIGTRAP:
		si->si_code = TRAP_BRKPT;
		break;
	default:
		proc_lock(p);
		si->si_pid = p->si_pid;
		si->si_uid = p->si_uid;
		si->si_code = p->si_code;
		status = p->si_status;
		p->si_pid = 0;
		p->si_uid = 0;
		p->si_code = 0;
		p->si_status = 0;
		proc_unlock(p);
		if (si->si_code == CLD_EXITED && WIFSIGNALED(status)) {
			si->si_code = WCOREDUMP(status) ? CLD_DUMPED : CLD_KILLED;
			status = W_EXITCODE(status, status);
		}
		si->si_status = WEXITSTATUS(status);
		break;
	}
}

/* Called, and returns, with the proc lock held. */
void
sendsig(struct proc *p, user_addr_t catcher, int sig, int mask,
    __unused uint32_t code)
{
	thread_t thread = current_thread();
	struct uthread *ut = get_bsdthread_info(thread);
	struct sigacts *ps = p->p_sigacts;
	user_addr_t trampact = ps->ps_trampact[sig];
	int sigonstack = (ps->ps_sigonstack & sigmask(sig)) != 0;
	int infostyle = (ps->ps_siginfo & sigmask(sig)) ? UC_FLAVOR : UC_TRAD;
	int oonstack = ut->uu_sigstk.ss_flags & SA_ONSTACK;
	int stack_size = 0;
	struct sigframe32 frame;
	arm_thread_state_t ts;
	mach_msg_type_number_t count;
	uint32_t sp;

	proc_unlock(p);

	bzero(&frame, sizeof(frame));
	count = ARM_THREAD_STATE_COUNT;
	if (thread_getstatus(thread, ARM_THREAD_STATE,
	    (thread_state_t)&frame.mctx.ss, &count) != KERN_SUCCESS)
		goto bad;
	count = ARM_VFP_STATE_COUNT;
	if (thread_getstatus(thread, ARM_VFP_STATE,
	    (thread_state_t)&frame.mctx.fs, &count) != KERN_SUCCESS)
		goto bad;
	count = ARM_EXCEPTION_STATE_COUNT;
	if (thread_getstatus(thread, ARM_EXCEPTION_STATE,
	    (thread_state_t)&frame.mctx.es, &count) != KERN_SUCCESS)
		goto bad;
	ts = frame.mctx.ss;

	if ((ut->uu_flag & UT_ALTSTACK) && !oonstack && sigonstack) {
		stack_size = (int)ut->uu_sigstk.ss_size;
		sp = (uint32_t)ut->uu_sigstk.ss_sp + (uint32_t)stack_size;
		ut->uu_sigstk.ss_flags |= SA_ONSTACK;
	} else {
		sp = ts.sp;
	}
	sp = (sp - (uint32_t)sizeof(frame)) & ~(SIG_STACK_ALIGN - 1);

	frame.puctx = sp + (uint32_t)offsetof(struct sigframe32, uctx);
	frame.uctx.uc_onstack = oonstack;
	frame.uctx.uc_sigmask = (sigset_t)mask;
	frame.uctx.uc_stack.ss_sp = sp;
	frame.uctx.uc_stack.ss_size = (user32_size_t)stack_size;
	if (oonstack)
		frame.uctx.uc_stack.ss_flags |= SS_ONSTACK;
	frame.uctx.uc_mcsize = sizeof(frame.mctx);
	frame.uctx.uc_mcontext = sp + (uint32_t)offsetof(struct sigframe32, mctx);
	fill_siginfo(p, ut, sig, &frame.sinfo, &frame.mctx);
	if (copyout(&frame, (user_addr_t)sp, sizeof(frame)))
		goto bad;

	ts.r[0] = (uint32_t)catcher;
	ts.r[1] = (uint32_t)infostyle;
	ts.r[2] = (uint32_t)sig;
	ts.r[3] = sp + (uint32_t)offsetof(struct sigframe32, sinfo);
	ts.sp = sp;
	ts.pc = (uint32_t)trampact & ~1u;
	ts.cpsr = (trampact & 1) ? PSR_THUMB : 0;
	if (thread_setstatus(thread, ARM_THREAD_STATE, (thread_state_t)&ts,
	    ARM_THREAD_STATE_COUNT) != KERN_SUCCESS)
		goto bad;

	proc_lock(p);
	return;

bad:
	proc_lock(p);
	SIGACTION(p, SIGILL) = SIG_DFL;
	p->p_sigignore &= ~sigmask(SIGILL);
	p->p_sigcatch &= ~sigmask(SIGILL);
	ut->uu_sigmask &= ~sigmask(SIGILL);
	proc_unlock(p);
	psignal_locked(p, SIGILL);
	proc_lock(p);
}

int
sigreturn(__unused struct proc *p, struct sigreturn_args *uap,
    __unused int *retval)
{
	thread_t thread = current_thread();
	struct uthread *ut = get_bsdthread_info(thread);
	struct user_ucontext32 uctx;
	struct mcontext32 mctx;
	int error;

	/* Only changes the "on the alternate stack" flag (longjmp). */
	if ((uint32_t)uap->infostyle == UC_SET_ALT_STACK) {
		ut->uu_sigstk.ss_flags |= SA_ONSTACK;
		return 0;
	} else if ((uint32_t)uap->infostyle == UC_RESET_ALT_STACK) {
		ut->uu_sigstk.ss_flags &= ~SA_ONSTACK;
		return 0;
	}

	if ((error = copyin(uap->uctx, &uctx, sizeof(uctx))) != 0)
		return error;
	if ((error = copyin((user_addr_t)uctx.uc_mcontext, &mctx, sizeof(mctx))) != 0)
		return error;

	if (uctx.uc_onstack & 1)
		ut->uu_sigstk.ss_flags |= SA_ONSTACK;
	else
		ut->uu_sigstk.ss_flags &= ~SA_ONSTACK;
	ut->uu_sigmask = uctx.uc_sigmask & ~sigcantmask;
	if (ut->uu_siglist & ~ut->uu_sigmask)
		signal_setast(thread);

	/* machine_thread_set_state() keeps user mode's CPSR safe. */
	if (thread_setstatus(thread, ARM_THREAD_STATE, (thread_state_t)&mctx.ss,
	    ARM_THREAD_STATE_COUNT) != KERN_SUCCESS ||
	    thread_setstatus(thread, ARM_VFP_STATE, (thread_state_t)&mctx.fs,
	    ARM_VFP_STATE_COUNT) != KERN_SUCCESS)
		return EINVAL;
	return EJUSTRETURN;
}
