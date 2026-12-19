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
 * PiZXNU: machine-dependent pmap for the ARMv6 MMU (ARM1176JZF-S).
 *
 *  - TTBCR.N = 1 splits translation: TTBR0 covers 0-2 GB (user space, as on
 *    iOS) with an 8 KB first-level table per user pmap; TTBR1 covers 2-4 GB
 *    with the kernel's 16 KB table (kernel at 0xC0000000, I/O, the commpage
 *    at 0xFFFF4000).
 *  - User mappings are non-global (nG) and tagged with the pmap's 8-bit ASID,
 *    so switching address spaces needs no TLB flush.
 *  - Second-level tables are 1 KB coarse tables (256 x 4 KB pages), four to
 *    a page.
 * Implemented in osfmk/arm/pmap.c (phase 3).
 */
#ifndef	_ARM_PMAP_H_
#define	_ARM_PMAP_H_

#include <mach/vm_types.h>
#include <mach/machine/vm_types.h>
#include <mach/vm_prot.h>
#include <mach/vm_statistics.h>
#include <kern/queue.h>
#include <vm/pmap.h>

#ifdef	MACH_KERNEL_PRIVATE
#include <kern/lock.h>
#endif

/* First-level (section/coarse) and second-level (small page) descriptors */
typedef uint32_t	tt_entry_t;
typedef uint32_t	pt_entry_t;
typedef uint32_t	pmap_paddr_t;

#define	ARM_TT_L1_SIZE		(16 * 1024)	/* full 4 GB table (kernel) */
#define	ARM_TT_L1_USER_SIZE	(8 * 1024)	/* TTBCR.N = 1: 0-2 GB */
#define	ARM_TT_L1_SHIFT		20		/* 1 MB per entry */
#define	ARM_TT_L2_SIZE		1024		/* coarse table */
#define	ARM_TT_L2_SHIFT		12		/* 4 KB per entry */
#define	ARM_TT_L2_ENTRIES	256

#define	ARM_USER_VA_LIMIT	0x80000000u	/* first address TTBR1 translates */

#define	PMAP_ASID_KERNEL	0		/* kernel mappings are global */
#define	PMAP_ASID_MAX		255

/*
 * Coarse tables come four to a page, for an aligned 4 MB "group" of the
 * address space; nesting (sharing another pmap's tables) works in groups.
 */
#define	PMAP_NEST_GRAIN		0x400000u
#define	PMAP_USER_GROUPS	(ARM_USER_VA_LIMIT / PMAP_NEST_GRAIN)	/* 512 */

struct pmap {
	tt_entry_t		*tte;		/* first-level table, kernel virtual */
	pmap_paddr_t		ttep;		/* ... and its physical address */
	unsigned int		tte_entries;	/* 2048 (user) or 4096 (kernel) */
	unsigned int		asid;		/* 1-255 for user pmaps, 0 = none */
	unsigned int		asid_gen;	/* generation asid belongs to */
	int			ref_count;
	boolean_t		is_nested;	/* mapped into other pmaps (pmap_nest) */
	boolean_t		nx_enabled;
	uint32_t		nested_groups[PMAP_USER_GROUPS / 32];	/* groups using another pmap's tables */
	queue_chain_t		pmaps;		/* all pmaps */
	struct pmap_statistics	stats;
};

#define PMAP_NULL		((pmap_t) 0)

extern struct pmap	kernel_pmap_store;

#define pmap_kernel()			(kernel_pmap)
#define	pmap_resident_count(pmap)	((pmap)->stats.resident_count)
#define	pmap_resident_max(pmap)		((pmap)->stats.resident_max)
#define pmap_remove_attributes(pmap,start,end)
#define pmap_copy(dpmap,spmap,da,len,sa)
#define	pmap_update()

#define pmap_kernel_va(VA)	\
	(((VA) >= VM_MIN_KERNEL_ADDRESS) && ((VA) <= VM_MAX_KERNEL_ADDRESS))

/* Loads the thread's address space into TTBR0 / CONTEXTIDR. */
extern void		pmap_switch(pmap_t pmap);

#define	PMAP_SWITCH_USER(th, new_map, my_cpu) {		\
	(th)->map = (new_map);				\
	pmap_switch((new_map)->pmap);			\
}

#define PMAP_ACTIVATE(pmap, th, cpu)	pmap_switch(pmap)
#define PMAP_DEACTIVATE(pmap, th, cpu)
#define PMAP_CONTEXT(pmap, th)

/* Cache attributes (the VM's WIMG flags, mapped to TEX/C/B in pmap.c) */
#define VM_WIMG_DEFAULT		(VM_MEM_COHERENT)
#define	VM_WIMG_COPYBACK	(VM_MEM_COHERENT)
#define VM_WIMG_IO		(VM_MEM_COHERENT | VM_MEM_NOT_CACHEABLE | VM_MEM_GUARDED)
#define VM_WIMG_WTHRU		(VM_MEM_WRITE_THROUGH | VM_MEM_COHERENT | VM_MEM_GUARDED)
#define VM_WIMG_WCOMB		(VM_MEM_NOT_CACHEABLE | VM_MEM_COHERENT)

#define SUPERPAGE_NBASEPAGES	1	/* no superpages */

/*
 * Physical RAM: the boot loader maps [gPhysBase, gPhysBase + gPhysSize)
 * at gVirtBase (0xC0000000) with 1 MB sections, and it stays mapped: the
 * "RAM window". Every page the VM manages lies inside it, so phystokv()
 * reaches any of them. The VM manages [avail_start, avail_end).
 */
extern pmap_paddr_t	avail_start, avail_end;
/* gVirtBase, gPhysBase, gPhysSize: declared in mach/arm/vm_param.h. */

static inline boolean_t
pmap_phys_in_window(pmap_paddr_t pa, vm_size_t len)
{
	return pa >= gPhysBase && pa - gPhysBase < gPhysSize &&
	    len <= gPhysSize - (pa - gPhysBase);
}

extern addr64_t		kvtophys(vm_offset_t va);
extern vm_offset_t	phystokv(pmap_paddr_t pa);
extern vm_offset_t	pmap_map(vm_offset_t va, vm_offset_t spa, vm_offset_t epa,
				 vm_prot_t prot, unsigned int flags);
extern vm_offset_t	pmap_map_bd(vm_offset_t va, vm_offset_t spa, vm_offset_t epa,
				    vm_prot_t prot);
struct boot_args;
extern void		arm_vm_init(struct boot_args *args);
extern ppnum_t		pmap_find_phys(pmap_t pmap, addr64_t va);
extern boolean_t	pmap_valid_page(ppnum_t pn);

/*
 * Called by the data/prefetch abort handler before vm_fault(): fixes up
 * the reference/modify emulation (pmap.c). KERN_SUCCESS means retry.
 */
extern kern_return_t	arm_fast_fault(pmap_t pmap, vm_map_offset_t va,
				       vm_prot_t fault_type, boolean_t from_user);

/* Global pages in the top megabyte: vectors (0xFFFF0000), commpage. */
extern void		pmap_map_high_page(vm_offset_t va, ppnum_t pn, boolean_t user_ro);
extern void		pmap_disable_NX(pmap_t pmap);

extern void		flush_dcache(vm_offset_t va, unsigned length, boolean_t phys);
extern void		flush_dcache64(addr64_t va, unsigned length, boolean_t phys);
extern void		invalidate_icache(vm_offset_t va, unsigned length, boolean_t phys);
extern void		invalidate_icache64(addr64_t va, unsigned length, boolean_t phys);

static inline void pmap_set_4GB_pagezero(__unused pmap_t pmap) {}
static inline void pmap_clear_4GB_pagezero(__unused pmap_t pmap) {}

#endif /* _ARM_PMAP_H_ */
