/*
 * Copyright (c) 2000-2007 Apple Inc. All rights reserved.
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
 * PiZXNU: ARM exception numbers (the value the vectors store in
 * arm_saved_state.exception) and the CHUD performance hooks kern/ast.c uses.
 */
#ifndef	_ARM_TRAP_H_
#define	_ARM_TRAP_H_

#define	T_ARM_RESET		0
#define	T_ARM_UNDEFINED		1	/* undefined instruction (also VFP disabled) */
#define	T_ARM_SWI		2	/* svc: system call */
#define	T_ARM_PREFETCH_ABORT	3	/* instruction fetch fault, bkpt */
#define	T_ARM_DATA_ABORT	4
#define	T_ARM_IRQ		6
#define	T_ARM_FIQ		7

#ifndef	ASSEMBLER

#include <mach/mach_types.h>

struct arm_saved_state;

extern void		sleh_undef(struct arm_saved_state *state);
extern void		sleh_swi(struct arm_saved_state *state);
extern void		sleh_abort(struct arm_saved_state *state, int type);
extern void		sleh_irq(struct arm_saved_state *state);

typedef kern_return_t (*perfCallback)(
				int			trapno,
				void			*regs,
				int			unused1,
				int			unused2);

extern volatile perfCallback perfTrapHook;
extern volatile perfCallback perfASTHook;
extern volatile perfCallback perfIntHook;

extern void		arm_exception_init(void);
extern void		arm_dispatch_exception(struct arm_saved_state *state);
extern void		arm_exception_check_ast(void);

#endif	/* ASSEMBLER */

#endif	/* _ARM_TRAP_H_ */
