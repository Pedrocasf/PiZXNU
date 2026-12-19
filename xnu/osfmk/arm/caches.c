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
 * PiZXNU: cache maintenance for the ARM1176's 16 KB L1 caches (32-byte
 * lines, no L2), and the machine-independent cache calls built on them.
 */

#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <arm/proc_reg.h>
#include <arm/pmap.h>

void	flush_dcache(vm_offset_t addr, unsigned count, int phys);
void	flush_dcache64(addr64_t addr, unsigned count, int phys);
void	invalidate_icache(vm_offset_t addr, unsigned count, int phys);
void	invalidate_icache64(addr64_t addr, unsigned count, int phys);
void	dcache_incoherent_io_flush64(addr64_t pa, unsigned int count);
void	dcache_incoherent_io_store64(addr64_t pa, unsigned int count);

void
arm_dcache_clean_range(uint32_t va, uint32_t len)
{
	uint32_t end = va + len;

	for (va &= ~(ARM_CACHE_LINE - 1); va < end; va += ARM_CACHE_LINE)
		arm_dcache_clean_line(va);
	arm_dsb();
}

void
arm_dcache_flush_range(uint32_t va, uint32_t len)
{
	uint32_t end = va + len;

	for (va &= ~(ARM_CACHE_LINE - 1); va < end; va += ARM_CACHE_LINE)
		arm_dcache_flush_line(va);
	arm_dsb();
}

/*
 * Invalidate without writing back. Partial lines at either end are
 * cleaned and invalidated instead, so neighbouring data survives.
 */
void
arm_dcache_inval_range(uint32_t va, uint32_t len)
{
	uint32_t end = va + len;

	if (va & (ARM_CACHE_LINE - 1)) {
		arm_dcache_flush_line(va);
		va = (va + ARM_CACHE_LINE) & ~(ARM_CACHE_LINE - 1);
	}
	if (end & (ARM_CACHE_LINE - 1)) {
		arm_dcache_flush_line(end);
		end &= ~(ARM_CACHE_LINE - 1);
	}
	for (; va < end; va += ARM_CACHE_LINE)
		arm_dcache_inval_line(va);
	arm_dsb();
}

void
arm_dcache_clean_all(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 0" :: "r"(0) : "memory");
	arm_dsb();
}

/*
 * ARM1176 erratum 411920: "Invalidate Entire Instruction Cache" can miss
 * lines. The workaround (as in Linux): with interrupts off, issue it four
 * times, then eleven NOPs.
 */
void
arm_icache_inval_all(void)
{
	uint32_t s = arm_disable_interrupts();

	__asm__ volatile(
	    "mcr p15, 0, %0, c7, c5, 0\n\t"
	    "mcr p15, 0, %0, c7, c5, 0\n\t"
	    "mcr p15, 0, %0, c7, c5, 0\n\t"
	    "mcr p15, 0, %0, c7, c5, 0\n\t"
	    :: "r"(0) : "memory");
	arm_restore_interrupts(s);
	__asm__ volatile("nop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\t"
	    "nop\n\tnop\n\tnop\n\tnop\n\tnop" ::: "memory");
	/* Branch predictor too: its targets may be stale. */
	__asm__ volatile("mcr p15, 0, %0, c7, c5, 6" :: "r"(0) : "memory");
	arm_isb();
}

/*
 * Physical ranges are reached through the kernel's RAM window; anything
 * outside it (device memory) is never cached.
 */
static boolean_t
range_kva(addr64_t addr, unsigned count, int phys, uint32_t *va)
{
	if (!phys) {
		*va = (uint32_t)addr;
		return TRUE;
	}
	if (!pmap_phys_in_window((pmap_paddr_t)addr, count))
		return FALSE;
	*va = (uint32_t)phystokv((pmap_paddr_t)addr);
	return TRUE;
}

void
flush_dcache(vm_offset_t addr, unsigned count, int phys)
{
	flush_dcache64((addr64_t)addr, count, phys);
}

void
flush_dcache64(addr64_t addr, unsigned count, int phys)
{
	uint32_t va;

	if (range_kva(addr, count, phys, &va))
		arm_dcache_flush_range(va, count);
}

/* The data side is cleaned first, so newly written code is in memory. */
void
invalidate_icache(vm_offset_t addr, unsigned count, int phys)
{
	invalidate_icache64((addr64_t)addr, count, phys);
}

void
invalidate_icache64(addr64_t addr, unsigned count, int phys)
{
	uint32_t va;

	if (range_kva(addr, count, phys, &va))
		arm_dcache_clean_range(va, count);
	arm_icache_inval_all();
}

/* Before a device reads memory, and after it has written memory. */
void
dcache_incoherent_io_flush64(addr64_t pa, unsigned int count)
{
	flush_dcache64(pa, count, TRUE);
}

void
dcache_incoherent_io_store64(addr64_t pa, unsigned int count)
{
	uint32_t va;

	if (range_kva(pa, count, TRUE, &va))
		arm_dcache_clean_range(va, count);
}
