/*
 * Copyright (c) 1998-2010 Apple Inc. All rights reserved.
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
 * PiZXNU: ARMv6 implementation of IOKit's shared spin lock primitives
 * (the ARM counterpart of iokit/IOKit/i386/IOSharedLockImp.h). Assembled
 * into the kernel; user space uses the commpage versions.
 *
 *   void _IOSpinUnlock(volatile int *l)    store 0, after a barrier
 *   int  _IOTrySpinLock(volatile int *l)   0 -> nonzero atomically; 1 on success
 */
#ifndef _IOKIT_IOSHAREDLOCKIMP_H
#define _IOKIT_IOSHAREDLOCKIMP_H

#ifndef KERNEL
#error this file for kernel only; comm page has user versions
#endif

	.text
	.align	2
	.code	32		/* ARM state; not ".arm": XNU's build defines "arm" */

	.globl	_ev_unlock
	.globl	_IOSpinUnlock
_ev_unlock:
_IOSpinUnlock:
	mov	r1, #0
	mcr	p15, 0, r1, c7, c10, 5		/* DMB */
	str	r1, [r0]
	bx	lr

	.globl	_ev_try_lock
	.globl	_IOTrySpinLock
_ev_try_lock:
_IOTrySpinLock:
	mov	r2, r0
1:	ldrex	r1, [r2]
	cmp	r1, #0
	bne	2f				/* already held */
	mvn	r1, #0
	strex	r3, r1, [r2]
	cmp	r3, #0
	bne	1b				/* lost the reservation: retry */
	mcr	p15, 0, r3, c7, c10, 5		/* DMB */
	mov	r0, #1
	bx	lr
2:	clrex
	mov	r0, #0
	bx	lr

#endif /* ! _IOKIT_IOSHAREDLOCKIMP_H */
