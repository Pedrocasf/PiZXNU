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
 * Please see the License for the specific language governing permissions and
 * limitations under the License.
 * 
 * @APPLE_OSREFERENCE_LICENSE_HEADER_END@
 */

/*
 * PiZXNU: ARM machine-dependent routines 1504's shared code calls.
 *
 * Interrupt enable/disable is the CPSR.I bit. There is one core, so
 * "preemption" is only the current thread's AST mask: cause_ast_check()
 * has nothing remote to wake, and the AST is taken on the way out of an
 * exception (osfmk/arm/exception.c) or by _enable_preemption().
 *
 * Interrupts here are IRQ only; FIQ is left available for a debugger.
 */

#include <mach/mach_types.h>
#include <mach/boolean.h>
#include <mach/machine.h>
#include <mach/processor_info.h>
#include <vm/cpm.h>
#include <vm/vm_page.h>
#include <vm/pmap.h>
#include <kern/kern_types.h>
#include <kern/processor.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <kern/debug.h>
#include <kern/startup.h>
#include <kern/pms.h>
#include <arm/trap.h>
#include <kern/machine.h>
#include <kern/misc_protos.h>
#include <kern/sched_prim.h>
#include <kern/simple_lock.h>
#include <kern/spl.h>
#include <kern/ast.h>
#include <kern/etimer.h>
#include <pexpert/pexpert.h>
#include <IOKit/IOPlatformExpert.h>

#include <arm/cpu_data.h>
#include <arm/cpu_data_internal.h>
#include <arm/machine_routines.h>
#include <arm/machine_cpu.h>
#include <arm/proc_reg.h>

#define ARM_MAX_CPUS	1

extern unsigned int	real_ncpus;
extern unsigned int	max_ncpus;

/* ---- interrupt state ---- */

boolean_t
ml_get_interrupts_enabled(void)
{
	uint32_t cpsr;

	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	return (cpsr & 0x80) == 0;	/* CPSR.I */
}

boolean_t
ml_set_interrupts_enabled(boolean_t enable)
{
	uint32_t cpsr;

	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	if (enable)
		__asm__ volatile("cpsie i" ::: "memory");
	else
		__asm__ volatile("cpsid i" ::: "memory");
	return (cpsr & 0x80) == 0;
}

boolean_t
ml_at_interrupt_context(void)
{
	return arm_cpu_datap()->cpu_interrupt_level != 0;
}

/*
 * CHUD's "cause an interrupt" hook. With no trap vectors wired up yet there
 * is nothing to inject; panic as the Intel port does rather than lie.
 */
void
ml_cause_interrupt(void)
{
	panic("ml_cause_interrupt not defined yet on ARM");
}

void
ml_init_interrupt(void)
{
	/* Nothing to set up beyond the vector table, which lives in exception.c. */
}

/*
 * The BCM2835 has one interrupt line into the ARM core; devices are
 * demultiplexed by the platform expert's interrupt controller, which will
 * call this to install a handler. Remember it for the IRQ dispatcher.
 */
static void	*arm_interrupt_nub;
static int	arm_interrupt_source;
static void	*arm_interrupt_target;
static IOInterruptHandler arm_interrupt_handler;
static void	*arm_interrupt_refcon;

void
ml_install_interrupt_handler(void *nub, int source, void *target,
    IOInterruptHandler handler, void *refCon)
{
	arm_interrupt_nub = nub;
	arm_interrupt_source = source;
	arm_interrupt_target = target;
	arm_interrupt_handler = handler;
	arm_interrupt_refcon = refCon;
}

void
ml_thread_policy(thread_t thread, unsigned policy_id,
    unsigned policy_info)
{
	(void)policy_id;

	if (policy_info & MACHINE_NETWORK_WORKLOOP) {
		spl_t s = splsched();

		thread_lock(thread);
		set_priority(thread, thread->priority + 1);
		thread_unlock(thread);
		splx(s);
	}
}

/* ---- idle and shutdown ---- */

void
machine_signal_idle(processor_t processor)
{
	(void)processor;
}

void
machine_idle(void)
{
	/*
	 * Called with IRQs off. Wait first, then let the interrupt in: WFI
	 * also wakes for a masked IRQ, while enabling first would lose one
	 * that arrives just before the WFI. The DSB drains the write buffer.
	 */
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4\n\t"
	    "mcr p15, 0, %0, c7, c0, 4" :: "r"(0) : "memory");
	ml_set_interrupts_enabled(TRUE);
}

thread_t
machine_processor_shutdown(thread_t thread,
    void (*doshutdown)(processor_t), processor_t processor)
{
	(void)doshutdown;
	(void)processor;

	/*
	 * The boot CPU cannot be shut down: there is nowhere to run the
	 * shutdown context. processor_shutdown() never asks for it on this
	 * single-core part; return as the Intel port's Shutdown_context does
	 * not return either.
	 */
	return thread;
}

void
halt_all_cpus(boolean_t reboot)
{
	extern void pe_arm_reset(void) __attribute__((noreturn));
	extern void arm_console_hold(boolean_t, const char *) __attribute__((noreturn));

	/*
	 * PEHaltRestart() tells IOKit's power management; no driver switches
	 * the board off yet, so it returns. The board has no power switch
	 * either: a halt keeps the consoles alive for tools/piload.
	 */
	if (reboot) {
		printf("MACH Reboot\n");
		PEHaltRestart(kPERestartCPU);
		pe_arm_reset();
	} else {
		printf("CPU halted\n");
		PEHaltRestart(kPEHaltCPU);
		arm_console_hold(TRUE, "CPU halted");
	}
}

void
halt_cpu(void)
{
	halt_all_cpus(FALSE);
}

char *
machine_boot_info(char *buf, vm_size_t size)
{
	(void)buf;
	(void)size;
	return PE_boot_args();
}

/* ---- AST and CPU plumbing ---- */

ast_t *
ast_pending(void)
{
	return &arm_cpu_datap()->cpu_pending_ast;
}

void
init_ast_check(processor_t processor)
{
	(void)processor;
}

void
cause_ast_check(processor_t processor)
{
	/*
	 * Only the current CPU needs it, and it checks the mask at the next
	 * exception return; an IPI to ourselves would add nothing on one core.
	 */
	(void)processor;
}

/* ---- maximum CPU count ---- */

static int max_cpus_initialized;

void
ml_init_max_cpus(unsigned int max_cpus)
{
	if (max_cpus_initialized)
		return;

	if (max_cpus > 0 && max_cpus <= ARM_MAX_CPUS) {
		machine_info.max_cpus = (integer_t)MIN(max_cpus, max_ncpus);
		machine_info.physical_cpu_max = (integer_t)max_cpus;
		machine_info.logical_cpu_max = (integer_t)max_cpus;
	}
	max_cpus_initialized = 1;
}

unsigned int
ml_get_max_cpus(void)
{
	return machine_info.max_cpus ? (unsigned int)machine_info.max_cpus :
	    max_ncpus;
}

void
ml_cpu_up(void)
{
	(void)hw_atomic_add(&machine_info.physical_cpu, 1);
	(void)hw_atomic_add(&machine_info.logical_cpu, 1);
}

void
ml_cpu_down(void)
{
	(void)hw_atomic_sub(&machine_info.physical_cpu, 1);
	(void)hw_atomic_sub(&machine_info.logical_cpu, 1);
}

void
ml_cpu_get_info(ml_cpu_info_t *info)
{
	if (info == (ml_cpu_info_t *)0)
		return;

	/* ARM1176JZF-S: 16 KB I-cache and 16 KB D-cache, 32-byte lines. */
	info->vector_unit = 0;
	info->cache_line_size = 32;
	info->l1_icache_size = 16 * 1024;
	info->l1_dcache_size = 16 * 1024;
	info->l2_settings = 0;
	info->l2_cache_size = 0xFFFFFFFF;
	info->l3_settings = 0;
	info->l3_cache_size = 0xFFFFFFFF;
}

/* ---- miscellaneous machine hooks ---- */

void
ml_init_lock_timeout(void)
{
	/* hw_lock_to()'s timeout counts spin iterations (osfmk/arm/locks_arm.c). */
}

void
machine_run_count(uint32_t count)
{
	(void)count;
}

boolean_t
machine_processor_is_inactive(processor_t processor)
{
	(void)processor;
	return FALSE;
}

processor_t
machine_choose_processor(processor_set_t pset, processor_t processor)
{
	(void)pset;
	return processor;
}

boolean_t
machine_timeout_suspended(void)
{
	return FALSE;
}

vm_offset_t
ml_stack_remaining(void)
{
	uintptr_t local = (uintptr_t)&local;
	thread_t thread = current_thread();

	if (thread == THREAD_NULL || thread->kernel_stack == 0)
		return 0;
	return (vm_offset_t)(local - thread->kernel_stack);
}

void
machine_callstack(natural_t *buf, vm_size_t callstack_max)
{
	(void)buf;
	(void)callstack_max;
}

void
consider_machine_collect(void)
{
}

void
consider_machine_adjust(void)
{
}

/* Power management stepping is not implemented on the BCM2835. */
kern_return_t
pmsControl(uint32_t request, user_addr_t reqaddr, uint32_t reqsize)
{
	(void)request;
	(void)reqaddr;
	(void)reqsize;
	return KERN_FAILURE;
}

volatile perfCallback perfASTHook = NULL;

/* ---- machine init / slave init ---- */

extern void clock_config(void);

void
machine_init(void)
{
	debug_log_init();
	clock_config();
}

void
slave_machine_init(void *param)
{
	(void)param;
	cpu_machine_init();
	clock_init();
}

void machine_conf(void);
void machine_startup(void);

void
machine_conf(void)
{
	machine_info.memory_size = mem_size;
}

/*
 * Called by arm_init() once the vm/pmap tables are live. Starts the Mach
 * bootstrap thread through kernel_bootstrap().
 */
void
machine_startup(void)
{
	extern int arm_systrace;
	extern char arm_systrace_name[17];
	extern int arm_profile;

	(void)PE_parse_boot_argn("profile", &arm_profile, sizeof(arm_profile));
	(void)PE_parse_boot_argn("systrace", &arm_systrace, sizeof(arm_systrace));
	(void)PE_parse_boot_argn("systrace_name", arm_systrace_name,
	    sizeof(arm_systrace_name));
	machine_conf();
	kernel_bootstrap();
	/*NOTREACHED*/
}

/*
 * Contiguous memory for good, as large as it takes. It costs no address space
 * (unlike kmem_alloc_contig): the kernel sees all RAM at a fixed place anyway.
 * Returns 0 if there is none.
 */
vm_offset_t	arm_contiguous_memory(vm_size_t size, uint32_t *physical);
extern void	pmap_allow_large(pmap_paddr_t start, vm_size_t size);

vm_offset_t
arm_contiguous_memory(vm_size_t size, uint32_t *physical)
{
	vm_page_t pages;

	if (cpm_allocate(round_page(size), &pages, 0, 0, TRUE,
	    0) != KERN_SUCCESS)
		return 0;
	*physical = (uint32_t)pages->phys_page << PAGE_SHIFT;
	pmap_allow_large((pmap_paddr_t)*physical, round_page(size));
	return phystokv((pmap_paddr_t)*physical);
}
