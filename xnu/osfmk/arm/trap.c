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
 * PiZXNU: C side of the ARM exception vectors (vectors.s).
 *
 * The assembly has already saved the full register state into the thread's
 * machine.uss for user exceptions, or into an arm_saved_state on the
 * kernel stack for kernel exceptions, and calls arm_dispatch_exception()
 * with a pointer to it. arm_exception_check_ast() runs on the way back to
 * user mode and takes any pending AST (the same job return_from_trap does on
 * x86).
 *
 * System calls: the iOS ARM ABI is svc #0x80 with the number in r12. Positive
 * numbers and 0 are BSD calls (bsd/dev/arm/systemcalls.c), negative ones Mach
 * traps, and 0x80000000 a machine-dependent call (both in bsd_arm.c).
 */

#include <mach/mach_types.h>
#include <mach/boolean.h>
#include <mach/kern_return.h>
#include <mach/exception.h>
#include <mach/vm_param.h>
#include <mach/vm_prot.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <kern/processor.h>
#include <kern/ast.h>
#include <kern/sched_prim.h>
#include <kern/debug.h>
#include <kern/misc_protos.h>
#include <vm/vm_map.h>
#include <vm/vm_kern.h>
#include <vm/vm_fault.h>

#include <arm/thread.h>
#include <arm/trap.h>
#include <arm/vfp.h>
#include <arm/pmap.h>
#include <arm/proc_reg.h>
#include <arm/cpu_data_internal.h>
#include <arm/machine_routines.h>
#include <arm/rtclock.h>
#include <arm/bcm2835_timer.h>
#include <pexpert/arm/bcm2835.h>

static inline uint32_t
read_dfsr(void)
{
	uint32_t v;

	__asm__ volatile("mrc p15, 0, %0, c5, c0, 0" : "=r"(v));
	return v;
}

static inline uint32_t
read_dfar(void)
{
	uint32_t v;

	__asm__ volatile("mrc p15, 0, %0, c6, c0, 0" : "=r"(v));
	return v;
}

static inline uint32_t
read_ifsr(void)
{
	uint32_t v;

	__asm__ volatile("mrc p15, 0, %0, c5, c0, 1" : "=r"(v));
	return v;
}

/*
 * Faults the VM can resolve: translation, access flag and permission. The
 * others (alignment, debug, external aborts) would come back forever if
 * vm_fault() found the page present and we retried the instruction.
 */
static boolean_t
fault_is_vm(uint32_t fsr)
{
	switch (((fsr >> 6) & 0x10) | (fsr & 0xf)) {	/* FS[4], FS[3:0] */
	case 0x5: case 0x7:	/* translation: section, page */
	case 0x3: case 0x6:	/* access flag */
	case 0xd: case 0xf:	/* permission */
		return TRUE;
	default:
		return FALSE;
	}
}

static boolean_t
saved_state_is_user(arm_saved_state_t *state)
{
	uint32_t mode = state->cpsr & 0x1f;

	return (mode == 0x10) || (mode == 0x1f);	/* USR or SYS */
}

/* bsd_arm.c and bsd/dev/arm/systemcalls.c */
extern void	arm_user_exception(int, mach_exception_code_t,
		    mach_exception_subcode_t);
extern void	mach_call_munger(arm_saved_state_t *);
extern void	machdep_call(arm_saved_state_t *);
extern void	unix_syscall(arm_saved_state_t *);

void
sleh_undef(arm_saved_state_t *state)
{
	if (saved_state_is_user(state)) {
		/* lr points after the instruction; report the instruction. */
		state->pc -= (state->cpsr & 0x20) ? 2 : 4;
		if (arm_vfp_fault())
			return;		/* VFP was off: try again */
		if (arm_vfp_exception()) {
			ml_set_interrupts_enabled(TRUE);
			arm_user_exception(EXC_ARITHMETIC, 0, state->pc);
			/*NOTREACHED*/
		}
		ml_set_interrupts_enabled(TRUE);
		arm_user_exception(EXC_BAD_INSTRUCTION, EXC_ARM_UNDEFINED, state->pc);
		/*NOTREACHED*/
	}
	panic("undefined instruction before 0x%08x (cpsr 0x%08x, r0 0x%08x)",
	    state->pc, state->cpsr, state->r[0]);
}

void
sleh_swi(arm_saved_state_t *state)
{
	if (!saved_state_is_user(state))
		panic("svc in the kernel (pc 0x%08x cpsr 0x%08x)",
		    state->pc, state->cpsr);

	/* Everything is saved in the thread: system calls may block. */
	ml_set_interrupts_enabled(TRUE);
	if (state->r[12] == 0x80000000u)
		machdep_call(state);
	else if ((int)state->r[12] < 0)
		mach_call_munger(state);
	else
		unix_syscall(state);
}

void
sleh_abort(arm_saved_state_t *state, int type)
{
	uint32_t fsr, far;
	vm_prot_t prot;
	vm_offset_t va;

	if (type == T_ARM_DATA_ABORT) {
		fsr = read_dfsr();
		far = read_dfar();
		prot = (fsr & (1u << 11)) ? (VM_PROT_READ | VM_PROT_WRITE) :
		    VM_PROT_READ;
	} else {
		/*
		 * On the ARM1176, c6,c0,1 is the watchpoint FAR, not the
		 * instruction FAR; the saved pc is the faulting address.
		 */
		fsr = read_ifsr();
		far = state->pc;
		prot = VM_PROT_EXECUTE;
	}
	state->fsr = fsr;
	state->far = far;
	va = trunc_page(far);

	/*
	 * The fault registers are read, so interrupts can come back on if the
	 * faulting code had them on: vm_fault() may take long or block.
	 */
	if ((state->cpsr & 0x80) == 0)
		ml_set_interrupts_enabled(TRUE);

	if (saved_state_is_user(state)) {
		thread_t cur = current_thread();
		vm_map_t map = cur->map;
		pmap_t pmap = map->pmap;

		if (fault_is_vm(fsr)) {
			kern_return_t kr;

			if (arm_fast_fault(pmap, va, prot, TRUE) == KERN_SUCCESS)
				return;
			kr = vm_fault(map, va, prot, FALSE, THREAD_ABORTSAFE,
			    NULL, 0);
			/* Aborted: a signal or termination is waiting. */
			if (kr == KERN_SUCCESS || kr == KERN_ABORTED)
				return;
			if (cur->task != kernel_task) {
				arm_user_exception(EXC_BAD_ACCESS, kr, far);
				/*NOTREACHED*/
			}
		} else if (cur->task != kernel_task) {
			switch (((fsr >> 6) & 0x10) | (fsr & 0xf)) {
			case 0x1:
				arm_user_exception(EXC_BAD_ACCESS,
				    EXC_ARM_DA_ALIGN, far);
				/*NOTREACHED*/
			case 0x2:	/* bkpt */
				arm_user_exception(EXC_BREAKPOINT,
				    EXC_ARM_BREAKPOINT, far);
				/*NOTREACHED*/
			default:	/* external aborts are the kernel's problem */
				break;
			}
		}

		arm_saved_state_t *upcb = cur->machine.upcb;
		kprintf("USER ABORT: pc %08x far %08x fsr %08x cpsr %08x lr %08x sp %08x\n",
		    state->pc, far, fsr, state->cpsr, state->lr, state->sp);
		kprintf("  thread %p task %p kernel_task %p upcb %p upcb_pc %08x continuation %p\n",
		    cur, cur->task, kernel_task, upcb,
		    upcb ? upcb->pc : 0, cur->continuation);
		kprintf("  state %x kstack %08x kstackptr %08x pri %x bound %p idle %p\n",
		    cur->state, cur->kernel_stack, cur->machine.kstackptr,
		    cur->sched_pri, cur->bound_processor,
		    current_processor()->idle_thread);
		panic("unhandled user %s abort at 0x%08x (fsr 0x%08x pc 0x%08x)",
		    (type == T_ARM_DATA_ABORT) ? "data" : "prefetch",
		    far, fsr, state->pc);
	} else {
		uint32_t fp;
		int i;

		/*
		 * A user address: copyin/copyout, whose page went away (or had
		 * its referenced/modified state cleared) after it was faulted in.
		 */
		vm_map_t map = (va < ARM_USER_VA_LIMIT) ? current_thread()->map :
		    kernel_map;

		if (fault_is_vm(fsr)) {
			if (map != kernel_map &&
			    arm_fast_fault(map->pmap, va, prot, FALSE) == KERN_SUCCESS)
				return;
			if (vm_fault(map, va, prot, FALSE, THREAD_UNINT, NULL,
			    0) == KERN_SUCCESS)
				return;
		}

		fp = state->r[7];
		kprintf("ABORT: pc %08x far %08x fsr %08x cpsr %08x lr %08x sp %08x\n",
		    state->pc, far, fsr, state->cpsr, state->lr, state->sp);
		for (i = 0; i < 12; i++) {
			if (fp < 0xC0000000u || fp >= 0xFFFF0000u ||
			    (fp & 3) != 0)
				break;
			kprintf("  bt %d: fp %08x lr %08x\n", i, fp,
			    *(uint32_t *)(fp + 4));
			fp = *(uint32_t *)fp;
		}
		panic("unhandled kernel %s abort at 0x%08x (fsr 0x%08x pc 0x%08x)",
		    (type == T_ARM_DATA_ABORT) ? "data" : "prefetch",
		    far, fsr, state->pc);
	}
}

extern void	arm_console_tick_intr(arm_saved_state_t *state);
extern void	pe_arm_console_intr(void);

/* The 3D unit's driver, once it is there. */
void		pe_arm_set_v3d_handler(void (*handler)(void *), void *arg);
static void	(*v3d_handler)(void *);
static void	*v3d_handler_arg;

void
pe_arm_set_v3d_handler(void (*handler)(void *), void *arg)
{
	v3d_handler_arg = arg;
	v3d_handler = handler;
}

/* The same for the SD card's. */
void		pe_arm_set_sd_handler(void (*handler)(void *), void *arg);
static void	(*sd_handler)(void *);
static void	*sd_handler_arg;

void
pe_arm_set_sd_handler(void (*handler)(void *), void *arg)
{
	sd_handler_arg = arg;
	sd_handler = handler;
}

void
sleh_irq(arm_saved_state_t *state)
{
	struct cpu_data *cpu = arm_cpu_datap();
	uint32_t pending, pending2;

	cpu->cpu_interrupt_level++;

	pending = arm_irq_pending1();
	pending2 = arm_irq_pending2();
	if (pending & BCM2835_IRQ_SYSTIMER1)
		rtclock_intr();
	if (pending & BCM2835_IRQ_SYSTIMER3)
		arm_console_tick_intr(state);
	if ((pending & BCM2835_IRQ_USB) ||
	    (pending2 & BCM2835_IRQ2_UART0))
		pe_arm_console_intr();
	if ((pending & BCM2835_IRQ_V3D) && v3d_handler != NULL)
		v3d_handler(v3d_handler_arg);
	if ((pending2 & BCM2835_IRQ2_EMMC) && sd_handler != NULL)
		sd_handler(sd_handler_arg);

	cpu->cpu_interrupt_level--;

	/*
	 * Kernel preemption, as on Intel and PowerPC: an urgent AST raised by
	 * this interrupt switches threads now, unless the interrupted code
	 * disabled preemption (then _enable_preemption() takes it).
	 */
	if (!saved_state_is_user(state) && cpu->cpu_interrupt_level == 0 &&
	    get_preemption_level() == 0 && (*ast_pending() & AST_URGENT))
		ast_taken(AST_PREEMPTION, FALSE);
}

void
arm_bad_user_return(thread_t thread, unsigned int caller, unsigned int fp,
    unsigned int sp)
{
	int i;

	kprintf("RETURN TO USER FROM KERNEL THREAD: thread %p task %p caller %08x "
	    "fp %08x sp %08x continuation %p kstackptr %x\n",
	    thread, thread->task, caller, fp, sp, thread->continuation,
	    thread->machine.kstackptr);
	for (i = 0; i < 16; i++) {
		if (fp < 0xC0000000u || fp >= 0xFFFF0000u || (fp & 3) != 0)
			break;
		kprintf("  bt %d: fp %08x lr %08x\n", i, fp,
		    *(uint32_t *)(fp + 4));
		fp = *(uint32_t *)fp;
	}
	panic("kernel thread returning to user mode");
}

void
arm_dispatch_exception(arm_saved_state_t *state)
{
	switch (state->exception) {
	case T_ARM_UNDEFINED:
		sleh_undef(state);
		break;
	case T_ARM_SWI:
		sleh_swi(state);
		break;
	case T_ARM_PREFETCH_ABORT:
		sleh_abort(state, T_ARM_PREFETCH_ABORT);
		break;
	case T_ARM_DATA_ABORT:
		sleh_abort(state, T_ARM_DATA_ABORT);
		break;
	case T_ARM_IRQ:
		sleh_irq(state);
		break;
	default:
		panic("arm_dispatch_exception: bad exception %u",
		    state->exception);
	}
}

void
arm_exception_check_ast(void)
{
	/*
	 * Test with interrupts off, and leave them off, so an AST raised after
	 * the last test is an interrupt still pending when user mode resumes.
	 */
	ml_set_interrupts_enabled(FALSE);
	while (*ast_pending() != AST_NONE) {
		ast_taken(AST_ALL, TRUE);
		ml_set_interrupts_enabled(FALSE);
	}
}

void
thread_syscall_return(kern_return_t ret)
{
	thread_t thread = current_thread();
	arm_saved_state_t *state = get_user_regs(thread);

	state->r[0] = (uint32_t)ret;
	thread_exception_return();
	/*NOTREACHED*/
}


/*
 * Map the vector page at 0xFFFF0000 and select high vectors.
 * Called once early in machine start-up, after arm_vm_init() has built the
 * top megabyte's translation table.
 */
extern char arm_exception_vectors[];

void
arm_exception_init(void)
{
	pmap_paddr_t pa;
	uint32_t sctlr;

	pa = (pmap_paddr_t)kvtophys((vm_offset_t)(uintptr_t)arm_exception_vectors);
	pmap_map_high_page(0xFFFF0000u, (ppnum_t)atop(pa), FALSE);

	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
	sctlr |= (1u << 13);			/* SCTLR.V: high vectors */
	__asm__ volatile("mcr p15, 0, %0, c1, c0, 0" :: "r"(sctlr) : "memory");
	arm_isb();

	arm_vfp_init();
}
