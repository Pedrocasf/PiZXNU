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
 * PiZXNU: ARM system call return. The iOS ARM ABI returns a syscall result
 * in r0/r1, with the carry flag saying "error" (r0 then holds errno). The
 * actual svc dispatch (system call table, Mach traps, machine-dependent
 * call) is phase 5; this is the return path those calls share.
 */

#include <mach/mach_types.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <sys/systm.h>
#include <sys/user.h>
#include <sys/errno.h>
#include <arm/thread.h>

#define PSR_CARRY	(1u << 29)

void
unix_syscall_return(int error)
{
	thread_t thread = current_thread();
	arm_saved_state_t *state = get_user_regs(thread);
	struct uthread *ut = (struct uthread *)get_bsdthread_info(thread);

	if (error == ERESTART) {
		/* svc is 4 bytes: back up to re-execute it */
		state->pc -= 4;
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
	thread_exception_return();
	/*NOTREACHED*/
}
