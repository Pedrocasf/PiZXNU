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
 * PiZXNU: ARM1176JZF-S (ARMv6) system-control coprocessor (CP15)
 * operations: TLB, caches, translation registers. One core, so the
 * barriers only order this CPU's own accesses and table walks.
 *
 * The data cache is 16 KB, 4-way: 4 KB per way, so it never aliases and
 * any virtual alias of a physical page sees the same lines.
 */
#ifndef _ARM_PROC_REG_H_
#define _ARM_PROC_REG_H_

#include <stdint.h>

#define ARM_CACHE_LINE		32

/* ARMv6 short descriptors (SCTLR.XP = 1, TEX remap off). */
#define ARM_TTE_TYPE_MASK	0x3
#define ARM_TTE_TYPE_FAULT	0x0
#define ARM_TTE_TYPE_TABLE	0x1		/* coarse page table */
#define ARM_TTE_TYPE_SECTION	0x2
#define ARM_TTE_TABLE_MASK	0xFFFFFC00u
#define ARM_TTE_SECTION_MASK	0xFFF00000u

#define ARM_PTE_TYPE_MASK	0x3		/* 0: fault, 1: large page, else small */
#define ARM_PTE_LARGE		0x1		/* 64 KB: 16 equal entries */
#define ARM_PTE_XN		0x1
#define ARM_PTE_SMALL		0x2
#define ARM_PTE_B		0x4
#define ARM_PTE_C		0x8
#define ARM_PTE_AP_MASK		0x230		/* APX (bit 9) + AP[1:0] (bits 5:4) */
#define ARM_PTE_AP_NONE		0x000		/* no access */
#define ARM_PTE_AP_KRW		0x010		/* privileged RW, user none */
#define ARM_PTE_AP_KRW_URO	0x020		/* privileged RW, user RO */
#define ARM_PTE_AP_RW		0x030		/* RW for both */
#define ARM_PTE_AP_KRO		0x210		/* privileged RO, user none */
#define ARM_PTE_AP_RO		0x220		/* RO for both */
#define ARM_PTE_TEX(x)		((x) << 6)
#define ARM_PTE_S		0x400
#define ARM_PTE_NG		0x800
#define ARM_PTE_PAGE_MASK	0xFFFFF000u

/* Memory types for small pages. */
#define ARM_PTE_MEM_WB		(ARM_PTE_TEX(1) | ARM_PTE_C | ARM_PTE_B)	/* normal, write-back write-allocate */
#define ARM_PTE_MEM_WT		(ARM_PTE_C)					/* normal, write-through */
#define ARM_PTE_MEM_NC		(ARM_PTE_TEX(1))				/* normal, non-cacheable */
#define ARM_PTE_MEM_DEVICE	(ARM_PTE_B)					/* shared device */
#define ARM_PTE_MEM_MASK	(ARM_PTE_TEX(7) | ARM_PTE_C | ARM_PTE_B)

/* TTBR attributes for table walks: inner cacheable, outer write-back WA. */
#define ARM_TTBR_ATTR		0x09

static inline void
arm_dsb(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" :: "r"(0) : "memory");
}

/* "Flush prefetch buffer": ARMv6's ISB. */
static inline void
arm_isb(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c5, 4" :: "r"(0) : "memory");
}

static inline void
arm_tlb_flush_all(void)
{
	arm_dsb();
	__asm__ volatile("mcr p15, 0, %0, c8, c7, 0" :: "r"(0) : "memory");
	arm_dsb();
	arm_isb();
}

/* One page, for one ASID or (for global entries) all of them. */
static inline void
arm_tlb_flush_mva(uint32_t va, unsigned int asid)
{
	arm_dsb();
	__asm__ volatile("mcr p15, 0, %0, c8, c7, 1" :: "r"((va & ~0xFFFu) | (asid & 0xFF)) : "memory");
	arm_dsb();
	arm_isb();
}

static inline void
arm_tlb_flush_asid(unsigned int asid)
{
	arm_dsb();
	__asm__ volatile("mcr p15, 0, %0, c8, c7, 2" :: "r"(asid & 0xFF) : "memory");
	arm_dsb();
	arm_isb();
}

static inline void
arm_dcache_clean_line(uint32_t va)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(va & ~(ARM_CACHE_LINE - 1)) : "memory");
}

static inline void
arm_dcache_flush_line(uint32_t va)	/* clean and invalidate */
{
	__asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(va & ~(ARM_CACHE_LINE - 1)) : "memory");
}

static inline void
arm_dcache_inval_line(uint32_t va)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c6, 1" :: "r"(va & ~(ARM_CACHE_LINE - 1)) : "memory");
}

/* Make a page-table write visible to the table walker. */
static inline void
arm_sync_tt(void *entry)
{
	arm_dcache_clean_line((uint32_t)entry);
	arm_dsb();
}

static inline uint32_t
arm_get_ttbr0(void)
{
	uint32_t v;
	__asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(v));
	return v;
}

static inline void
arm_set_ttbr0(uint32_t v)
{
	__asm__ volatile("mcr p15, 0, %0, c2, c0, 0" :: "r"(v) : "memory");
}

static inline void
arm_set_ttbr1(uint32_t v)
{
	__asm__ volatile("mcr p15, 0, %0, c2, c0, 1" :: "r"(v) : "memory");
}

static inline void
arm_set_ttbcr(uint32_t v)
{
	__asm__ volatile("mcr p15, 0, %0, c2, c0, 2" :: "r"(v) : "memory");
}

static inline void
arm_set_contextidr(uint32_t v)
{
	__asm__ volatile("mcr p15, 0, %0, c13, c0, 1" :: "r"(v) : "memory");
}

static inline uint32_t
arm_get_contextidr(void)
{
	uint32_t v;
	__asm__ volatile("mrc p15, 0, %0, c13, c0, 1" : "=r"(v));
	return v;
}

static inline uint32_t
arm_disable_interrupts(void)	/* returns the old CPSR */
{
	uint32_t cpsr;
	__asm__ volatile("mrs %0, cpsr\n\tcpsid if" : "=r"(cpsr) :: "memory");
	return cpsr;
}

static inline void
arm_restore_interrupts(uint32_t cpsr)
{
	__asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

/* Cache maintenance over ranges of kernel virtual addresses (caches.c). */
extern void	arm_dcache_clean_range(uint32_t va, uint32_t len);
extern void	arm_dcache_flush_range(uint32_t va, uint32_t len);
extern void	arm_dcache_inval_range(uint32_t va, uint32_t len);
extern void	arm_icache_inval_all(void);
extern void	arm_dcache_clean_all(void);

#endif /* _ARM_PROC_REG_H_ */
