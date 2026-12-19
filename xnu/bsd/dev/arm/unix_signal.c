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
 * machine_exception maps the architecture-independent exception codes to
 * SIGSEGV/SIGILL/SIGFPE. sendsig/sigreturn need the ARM signal context and
 * trampoline layout of iOS 4.2.1, which is phase 5; until then a signal
 * delivered to a user thread is fatal, which is visible instead of silent.
 */

#include <mach/mach_types.h>
#include <mach/exception.h>
#include <kern/thread.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/user.h>
#include <sys/sysproto.h>
#include <sys/signal.h>
#include <sys/signalvar.h>
#include <sys/errno.h>

boolean_t
machine_exception(int exception, mach_exception_code_t code,
    mach_exception_subcode_t subcode, int *unix_signal,
    mach_exception_code_t *unix_code)
{
	(void)subcode;
	switch (exception) {
	case EXC_BAD_ACCESS:
		*unix_signal = SIGSEGV;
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

void
sendsig(struct proc *p, user_addr_t catcher, int sig, int returnmask,
    uint32_t code)
{
	(void)p;
	(void)catcher;
	(void)returnmask;
	(void)code;
	panic("sendsig: signal %d not implemented on ARM yet", sig);
}

int
sigreturn(struct proc *p, struct sigreturn_args *uap, int *retval)
{
	(void)p;
	(void)uap;
	(void)retval;
	return EINVAL;
}
