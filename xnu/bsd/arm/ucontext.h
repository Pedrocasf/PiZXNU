/*
 * Copyright (c) 2002-2007 Apple Inc. All rights reserved.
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
/* PiZXNU: ARM counterpart of bsd/i386/ucontext.h. */
#ifndef _ARM_UCONTEXT_H_
#define _ARM_UCONTEXT_H_

#include <sys/appleapiopts.h>
#include <mach/thread_status.h>

#if !__DARWIN_UNIX03
struct mcontext
#else /* __DARWIN_UNIX03 */
struct __darwin_mcontext
#endif /* __DARWIN_UNIX03 */
{
	arm_exception_state_t	es;
	arm_thread_state_t	ss;
	arm_vfp_state_t		fs;
};

#if !defined(_POSIX_C_SOURCE) || defined(_DARWIN_C_SOURCE)
#define ARM_MCONTEXT_SIZE	(ARM_THREAD_STATE_COUNT + ARM_VFP_STATE_COUNT + ARM_EXCEPTION_STATE_COUNT) * sizeof(int)
#endif /* (!_POSIX_C_SOURCE || _DARWIN_C_SOURCE) */

#ifndef _MCONTEXT_T
#define _MCONTEXT_T
typedef __darwin_mcontext32_t	mcontext_t;
#endif

#endif /* _ARM_UCONTEXT_H_ */
