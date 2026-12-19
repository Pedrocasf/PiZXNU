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
 * PiZXNU: structure offsets and constants for ARM assembly. The build
 * compiles this to assembly (genassym.o) and turns each #DEFINITION# line
 * into a ".set NAME, value" in assym.s (osfmk/conf/Makefile.template).
 *
 * "%c0" prints the constant without ARM's '#' immediate prefix, which the
 * template's sed script would not strip, and the line starts with "@ "
 * because clang turns a leading '#' into '@' (ARM's comment character).
 */
#include <kern/thread.h>
#include <kern/ast.h>
#include <mach/arm/vm_param.h>
#include <arm/thread.h>
#include <arm/trap.h>

#ifndef offsetof
#define offsetof(type, member)	__builtin_offsetof(type, member)
#endif

#define DECLARE(SYM,VAL) \
	__asm("@ #DEFINITION#\t.set\t" SYM ",\t%c0" : : "n" ((unsigned int)(VAL)))

int	main(int argc, char **argv);

int
main(int argc, char **argv)
{
	(void)argc; (void)argv;

	/* struct arm_saved_state: what the exception vectors save */
	DECLARE("SS_R0",		offsetof(struct arm_saved_state, r[0]));
	DECLARE("SS_R4",		offsetof(struct arm_saved_state, r[4]));
	DECLARE("SS_SP",		offsetof(struct arm_saved_state, sp));
	DECLARE("SS_LR",		offsetof(struct arm_saved_state, lr));
	DECLARE("SS_PC",		offsetof(struct arm_saved_state, pc));
	DECLARE("SS_CPSR",		offsetof(struct arm_saved_state, cpsr));
	DECLARE("SS_FAR",		offsetof(struct arm_saved_state, far));
	DECLARE("SS_FSR",		offsetof(struct arm_saved_state, fsr));
	DECLARE("SS_EXC",		offsetof(struct arm_saved_state, exception));
	DECLARE("SS_SIZE",		sizeof(struct arm_saved_state));

	/* struct arm_vfpsaved_state */
	DECLARE("VSS_FPSCR",		offsetof(struct arm_vfpsaved_state, fpscr));
	DECLARE("VSS_FPEXC",		offsetof(struct arm_vfpsaved_state, fpexc));
	DECLARE("VSS_SIZE",		sizeof(struct arm_vfpsaved_state));

	/* struct arm_kernel_saved_state: what Switch_context saves */
	DECLARE("KSS_R4",		offsetof(struct arm_kernel_saved_state, r[0]));
	DECLARE("KSS_SP",		offsetof(struct arm_kernel_saved_state, sp));
	DECLARE("KSS_LR",		offsetof(struct arm_kernel_saved_state, lr));
	DECLARE("KSS_SIZE",		sizeof(struct arm_kernel_saved_state));

	/* struct thread */
	DECLARE("TH_UPCB",		offsetof(struct thread, machine.upcb));
	DECLARE("TH_USS",		offsetof(struct thread, machine.uss));
	DECLARE("TH_UVFP",		offsetof(struct thread, machine.uvfp));
	DECLARE("TH_KSTACKPTR",		offsetof(struct thread, machine.kstackptr));
	DECLARE("TH_PREEMPT",		offsetof(struct thread, machine.preemption_count));
	DECLARE("TH_CPUDATAP",		offsetof(struct thread, machine.CpuDatap));
	DECLARE("TH_KERNEL_STACK",	offsetof(struct thread, kernel_stack));
	DECLARE("TH_CTH_SELF",		offsetof(struct thread, machine.cthread_self));

	DECLARE("KERNEL_STACK_SIZE",	KERNEL_STACK_SIZE);

	/* exception numbers */
	DECLARE("T_ARM_UNDEFINED_NUM",	T_ARM_UNDEFINED);
	DECLARE("T_ARM_SWI_NUM",	T_ARM_SWI);
	DECLARE("T_ARM_PREFETCH_ABORT_NUM", T_ARM_PREFETCH_ABORT);
	DECLARE("T_ARM_DATA_ABORT_NUM",	T_ARM_DATA_ABORT);
	DECLARE("T_ARM_IRQ_NUM",	T_ARM_IRQ);

	DECLARE("AST_URGENT",		AST_URGENT);

	return 0;
}
