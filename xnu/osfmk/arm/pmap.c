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
 * PiZXNU: the ARMv6 pmap (ARM1176JZF-S, one core).
 *
 * Address space
 *	0x00000000-0x7FFFFFFF	user, TTBR0 (TTBCR.N = 1): an 8 KB first-level
 *				table per pmap, entries tagged with an ASID
 *	0x80000000-gVirtBase	unused
 *	gVirtBase (0xC0000000)	RAM window: all of RAM from gPhysBase, 1 MB
 *				sections set up by start.s; holds the kernel
 *	window end-0xEFFFF000	kernel_map (pmap_enter'ed pages); all its
 *				coarse tables are allocated at boot
 *	0xF0000000-0xF0FFFFFF	early I/O window (start.s)
 *	0xFFF00000-0xFFFFFFFF	vectors (0xFFFF0000)
 *	Kernel addresses go through TTBR1: the boot table, arm_bootpt.
 *
 * Page tables are reached through the RAM window (phystokv). Coarse
 * tables are 1 KB; a page holds the four for an aligned 4 MB group, and
 * a user pmap allocates them a group at a time.
 *
 * Reference and modify bits: ARMv6 has none in hardware, so user mappings
 * emulate them. A page not yet referenced is mapped no-access; a writable
 * page not yet modified is mapped read-only. The abort handler calls
 * arm_fast_fault(), which records the access and opens the mapping up.
 * Kernel and wired mappings are not emulated: they count as referenced,
 * and modified whenever writable.
 *
 * Every mapping of a RAM page has a pv entry (page -> pmap, va); the pv
 * entry also keeps the protection the VM allowed, which the hardware entry
 * may be narrower than. Kernel mappings use a static entry per kernel_map
 * page, so they never allocate: kernel pmap_enter() runs inside
 * kernel_memory_allocate() with the kernel object locked, where growing a
 * zone would deadlock. User entries come from a zone, through a free list.
 * Device memory has no pv entries.
 *
 * Locking: one global simple lock; on one core it only disables
 * preemption. Anything that can block (page-table pages, pv entries) is
 * allocated before taking it.
 */

#include <mach_ldebug.h>

#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <mach/vm_prot.h>
#include <mach/vm_attributes.h>
#include <kern/kalloc.h>
#include <kern/zalloc.h>
#include <kern/lock.h>
#include <kern/simple_lock.h>
#include <kern/misc_protos.h>
#include <kern/queue.h>
#include <kern/debug.h>
#include <vm/pmap.h>
#include <vm/vm_kern.h>
#include <vm/vm_map.h>
#include <vm/vm_object.h>
#include <vm/vm_page.h>
#include <string.h>
#include <libkern/kernel_mach_header.h>

#include <pexpert/arm/boot.h>
#include <arm/pmap.h>
#include <arm/proc_reg.h>
#include <arm/early_io.h>
#include <arm/machine_routines.h>

/* ---- globals the rest of the kernel uses ---- */

struct pmap	kernel_pmap_store;
pmap_t		kernel_pmap = &kernel_pmap_store;

unsigned long	gVirtBase, gPhysBase, gPhysSize;	/* mach/arm/vm_param.h */
pmap_paddr_t	avail_start, avail_end;

vm_size_t	mem_size;
uint64_t	max_mem;
uint64_t	mem_actual;
uint64_t	sane_size;
vm_offset_t	static_memory_end;	/* below: the RAM window (IOMemoryDescriptor) */

int		nx_enabled = 1;
int		allow_data_exec = 0;	/* iOS: no executable data or stack */
int		allow_stack_exec = 0;

/* Mach-O segment addresses libkern/iokit ask for (ios_init/OSKext/OSDebug). */
void			*sectPRELINKB;
unsigned long		sectSizePRELINK;
vm_offset_t		etext;

uint64_t	pmap_nesting_size_min = PMAP_NEST_GRAIN;
uint64_t	pmap_nesting_size_max = ARM_USER_VA_LIMIT;

/* Called from machine-dependent code elsewhere; no shared header declares them. */
void		mapping_set_mod(ppnum_t pn);
void		pmap_map_block(pmap_t pmap, addr64_t va, ppnum_t pa, uint32_t size,
		    vm_prot_t prot, int attr, unsigned int flags);
void		bcopy_phys(addr64_t src, addr64_t dst, vm_size_t len);

/* ---- layout ---- */

extern tt_entry_t	arm_bootpt[];		/* start.s: 16 KB first-level table */

#define ARM_KVA_END		ARM_EARLY_IO_VIRT	/* kernel_map ends here */
#define ARM_HIGH_MB		0xFFF00000u
#define ARM_SECTION_SIZE	0x00100000u

static vm_offset_t	virtual_avail, virtual_end;
static vm_offset_t	window_end;
static boolean_t	pmap_initialized;

static pmap_paddr_t	empty_ttep;	/* all-fault user table, for kernel threads */
static pmap_t		arm_active_pmap;	/* user pmap in TTBR0, or NULL */

/* One reserved kernel page for reaching physical memory outside the window. */
static vm_offset_t	cwin_va;
static pt_entry_t	*cwin_pte;

decl_simple_lock_data(static, pmap_lock_data)
#define PMAP_LOCK()	simple_lock(&pmap_lock_data)
#define PMAP_UNLOCK()	simple_unlock(&pmap_lock_data)

static queue_head_t	pmap_list;
static zone_t		pmap_zone;
static vm_object_t	pmap_tt_object;	/* page-table pages, at offset = physical address */

/* ---- physical pages: pv lists and attributes ---- */

typedef struct pv_entry {
	struct pv_entry	*next;
	pmap_t		pmap;
	vm_offset_t	va_flags;	/* page-aligned va | PV_* */
} pv_entry_t;

#define PV_WIRED	0x1
#define PV_W		0x2		/* the VM allows writes */
#define PV_X		0x4		/* the VM allows execution */
#define PV_VA(pv)	((pv)->va_flags & ~PAGE_MASK)

typedef struct {
	pv_entry_t	*list;
	uint32_t	attr;
} pv_head_t;

#define PA_REF		0x1		/* referenced (see refmod_of()) */
#define PA_MOD		0x2
#define PA_ISYNC	0x4		/* I-cache is in step with the page's contents */

static pv_head_t	*pv_head_table;
static pv_entry_t	*kernel_pv_table;	/* one per kernel_map page */
static zone_t		pv_zone;
static pv_entry_t	*pv_free_list;
static int		pv_free_count;

static inline boolean_t
pa_managed(pmap_paddr_t pa)
{
	return pmap_phys_in_window(pa, PAGE_SIZE);
}

static inline boolean_t
pv_is_kernel(pv_entry_t *pv)
{
	return pv >= kernel_pv_table &&
	    pv < kernel_pv_table + ((virtual_end - virtual_avail) >> PAGE_SHIFT);
}

static inline pv_head_t *
pv_head(pmap_paddr_t pa)
{
	return &pv_head_table[(pa - gPhysBase) >> PAGE_SHIFT];
}

static pv_entry_t *
pv_alloc_locked(void)
{
	pv_entry_t *pv = pv_free_list;

	if (pv != NULL) {
		pv_free_list = pv->next;
		pv_free_count--;
	}
	return pv;
}

/* Locked; zfree() can't be called with preemption off, hence the list. */
static void
pv_free_locked(pv_entry_t *pv)
{
	if (pv_is_kernel(pv))
		return;
	pv->next = pv_free_list;
	pv_free_list = pv;
	pv_free_count++;
}

/* A pv entry for a new user mapping; NULL only with PMAP_OPTIONS_NOWAIT. */
static pv_entry_t *
pv_get(unsigned int options)
{
	pv_entry_t *pv;

	PMAP_LOCK();
	pv = pv_alloc_locked();
	PMAP_UNLOCK();
	if (pv == NULL)
		pv = (pv_entry_t *)((options & PMAP_OPTIONS_NOWAIT) ?
		    zalloc_noblock(pv_zone) : zalloc(pv_zone));
	return pv;
}

static pv_entry_t *
pv_find_locked(pv_head_t *h, pmap_t pmap, vm_offset_t va, pv_entry_t ***linkp)
{
	pv_entry_t **link = &h->list;
	pv_entry_t *pv;

	for (pv = *link; pv != NULL; link = &pv->next, pv = *link) {
		if (pv->pmap == pmap && PV_VA(pv) == va) {
			if (linkp)
				*linkp = link;
			return pv;
		}
	}
	return NULL;
}

/* ---- page tables ---- */

static inline tt_entry_t *
pmap_tte(pmap_t pmap, vm_offset_t va)
{
	unsigned int i = va >> ARM_TT_L1_SHIFT;

	if (pmap->tte == NULL || i >= pmap->tte_entries)
		return NULL;
	return &pmap->tte[i];
}

/* The entry as the hardware sees it. All but readers want pmap_pte(). */
static inline pt_entry_t *
pmap_pte_raw(pmap_t pmap, vm_offset_t va)
{
	tt_entry_t *tte = pmap_tte(pmap, va);
	pt_entry_t *l2;

	if (tte == NULL || (*tte & ARM_TTE_TYPE_MASK) != ARM_TTE_TYPE_TABLE)
		return NULL;
	l2 = (pt_entry_t *)phystokv(*tte & ARM_TTE_TABLE_MASK);
	return &l2[(va >> ARM_TT_L2_SHIFT) & (ARM_TT_L2_ENTRIES - 1)];
}

static inline boolean_t
pte_valid(pt_entry_t pte)
{
	return (pte & ARM_PTE_TYPE_MASK) != 0;
}

static inline unsigned int
va_group(vm_offset_t va)
{
	return va / PMAP_NEST_GRAIN;
}

static inline boolean_t
pmap_group_nested(pmap_t pmap, vm_offset_t va)
{
	unsigned int g = va_group(va);

	return pmap != kernel_pmap && g < PMAP_USER_GROUPS &&
	    (pmap->nested_groups[g / 32] & (1u << (g % 32))) != 0;
}

static unsigned int
memtype_bits(pmap_paddr_t pa, unsigned int flags)
{
	unsigned int wimg = flags & VM_WIMG_MASK;

	if (flags & VM_WIMG_USE_DEFAULT)
		wimg = 0;
	if (wimg & VM_MEM_NOT_CACHEABLE)
		return (wimg & VM_MEM_GUARDED) ? ARM_PTE_MEM_DEVICE : ARM_PTE_MEM_NC;
	if (wimg & VM_MEM_WRITE_THROUGH)
		return ARM_PTE_MEM_WT;
	/* Default: cached for RAM, device for anything else. */
	return pmap_phys_in_window(pa, PAGE_SIZE) ? ARM_PTE_MEM_WB : ARM_PTE_MEM_DEVICE;
}

/* Kernel and wired mappings don't emulate reference/modify. */
static inline boolean_t
mapping_emulated(pmap_t pmap, unsigned int pvflags)
{
	return pmap != kernel_pmap && !(pvflags & PV_WIRED);
}

/*
 * The hardware entry for a mapping: pvflags is what the VM allows, attr the
 * page's reference/modify state, memtype the cache bits.
 */
static pt_entry_t
pte_build(pmap_t pmap, pmap_paddr_t pa, unsigned int pvflags, uint32_t attr,
    unsigned int memtype)
{
	pt_entry_t pte = (pa & ARM_PTE_PAGE_MASK) | ARM_PTE_SMALL | memtype;

	if (pmap == kernel_pmap) {
		pte |= (pvflags & PV_W) ? ARM_PTE_AP_KRW : ARM_PTE_AP_KRO;
		if (memtype == ARM_PTE_MEM_DEVICE)
			pte |= ARM_PTE_XN;
		return pte;
	}

	pte |= ARM_PTE_NG;
	if (!mapping_emulated(pmap, pvflags))
		pte |= (pvflags & PV_W) ? ARM_PTE_AP_RW : ARM_PTE_AP_RO;
	else if (!(attr & PA_REF))
		pte |= ARM_PTE_AP_NONE;
	else if ((pvflags & PV_W) && (attr & PA_MOD))
		pte |= ARM_PTE_AP_RW;
	else
		pte |= ARM_PTE_AP_RO;
	if ((!(pvflags & PV_X) && pmap->nx_enabled) || memtype == ARM_PTE_MEM_DEVICE)
		pte |= ARM_PTE_XN;
	return pte;
}

/* What attributes an unemulated mapping implies for its page. */
static inline uint32_t
attr_implied(unsigned int pvflags)
{
	return PA_REF | ((pvflags & PV_W) ? PA_MOD : 0);
}

/* ---- ASIDs ---- */

static uint32_t		asid_bitmap[256 / 32];
static unsigned int	asid_generation = 1;
static unsigned int	asid_next = 1;

/*
 * Give pmap an ASID of the current generation. When all 255 are taken, a
 * new generation starts: the TLB is flushed, and every pmap gets a new
 * ASID when it next runs. The running pmap keeps its number, which it
 * still uses in CONTEXTIDR. Interrupts are off.
 */
static void
pmap_asid_assign(pmap_t pmap)
{
	unsigned int i, a;

	if (pmap->asid_gen == asid_generation)
		return;
	for (i = 0; i < PMAP_ASID_MAX; i++) {
		a = asid_next + i;
		if (a > PMAP_ASID_MAX)
			a -= PMAP_ASID_MAX;
		if (!(asid_bitmap[a / 32] & (1u << (a % 32))))
			goto found;
	}
	asid_generation++;
	bzero(asid_bitmap, sizeof(asid_bitmap));
	asid_bitmap[0] = 1;		/* ASID 0: kernel only */
	arm_tlb_flush_all();
	if (arm_active_pmap != NULL) {
		a = arm_active_pmap->asid;
		asid_bitmap[a / 32] |= 1u << (a % 32);
		arm_active_pmap->asid_gen = asid_generation;
		if (arm_active_pmap == pmap)
			return;
	}
	a = asid_next;
	if (asid_bitmap[a / 32] & (1u << (a % 32)))
		a = (a % PMAP_ASID_MAX) + 1;
found:
	asid_bitmap[a / 32] |= 1u << (a % 32);
	asid_next = (a % PMAP_ASID_MAX) + 1;
	pmap->asid = a;
	pmap->asid_gen = asid_generation;
}

static inline boolean_t
pmap_has_tlb(pmap_t pmap)
{
	return pmap->asid != 0 && pmap->asid_gen == asid_generation;
}

static void
pmap_tlb_flush_page(pmap_t pmap, vm_offset_t va)
{
	if (pmap == kernel_pmap)
		arm_tlb_flush_mva(va, 0);	/* global entries match any ASID */
	else if (pmap->is_nested)
		arm_tlb_flush_all();		/* cached under every nesting pmap's ASID */
	else if (pmap_has_tlb(pmap))
		arm_tlb_flush_mva(va, pmap->asid);
}

static void
pmap_tlb_flush_pmap(pmap_t pmap)
{
	if (pmap == kernel_pmap || pmap->is_nested)
		arm_tlb_flush_all();
	else if (pmap_has_tlb(pmap))
		arm_tlb_flush_asid(pmap->asid);
}

/* ---- large pages ---- */

/*
 * The ARM1176 remembers 64 translations. Reading a picture down its columns
 * needs a new 4 KB page every other row, so it looked up nearly all of them
 * in memory. So 16 small pages of a user pmap that follow each other in
 * memory, start on a 64 KB boundary and are alike become one large page.
 *
 * That is only a different way to write the 16 entries. The rest of this file
 * knows small ones only: pmap_pte() splits a large page before anyone changes
 * a part of it. pmap_large says which memory: 0 none, 1 what
 * arm_contiguous_memory() gave out, 2 all (boot argument largepages=2, to
 * test this).
 */
#define LARGE_PAGES	16
#define LARGE_SIZE	(LARGE_PAGES * PAGE_SIZE)
/* Bits in the same place for both sizes: nG, S, APX, AP, C, B. */
#define PTE_SAME_BITS	0x00000E3Cu

int			pmap_large = 1;
uint32_t		pmap_large_made, pmap_large_split;	/* for thread_test.c */
static struct {
	pmap_paddr_t	start, end;
} large_ranges[4];
static unsigned int	large_range_count;

void			pmap_allow_large(pmap_paddr_t start, vm_size_t size);

void
pmap_allow_large(pmap_paddr_t start, vm_size_t size)
{
	if (large_range_count == sizeof(large_ranges) / sizeof(large_ranges[0]))
		return;			/* small pages do, too */
	large_ranges[large_range_count].start = start;
	large_ranges[large_range_count].end = start + size;
	large_range_count++;
}

static inline boolean_t
large_allowed(pmap_paddr_t pa)
{
	unsigned int i;

	for (i = 0; i < large_range_count; i++) {
		if (pa >= large_ranges[i].start &&
		    pa + LARGE_SIZE <= large_ranges[i].end)
			return TRUE;
	}
	return pmap_large > 1;
}

static inline boolean_t
pte_large(pt_entry_t pte)
{
	return (pte & ARM_PTE_TYPE_MASK) == ARM_PTE_LARGE;
}

static inline pmap_paddr_t
pte_pa(pt_entry_t pte, vm_offset_t va)
{
	if (pte_large(pte))
		return (pte & ~(LARGE_SIZE - 1)) |
		    (va & (LARGE_SIZE - 1) & ~PAGE_MASK);
	return pte & ARM_PTE_PAGE_MASK;
}

/*
 * Write all 16 entries around pte. The old size must be out of the TLB before
 * the new one is there. Locked; nobody uses these addresses meanwhile, since
 * there is one processor and interrupts touch no user memory.
 */
static void
pmap_write_group(pmap_t pmap, vm_offset_t va, pt_entry_t *first,
    pt_entry_t entry, pt_entry_t step)
{
	unsigned int i;

	va &= ~(LARGE_SIZE - 1);
	for (i = 0; i < LARGE_PAGES; i++)
		first[i] = 0;
	arm_sync_tt(&first[0]);
	arm_sync_tt(&first[LARGE_PAGES / 2]);
	if (pmap->is_nested)
		pmap_tlb_flush_pmap(pmap);
	else
		for (i = 0; i < LARGE_PAGES; i++)
			pmap_tlb_flush_page(pmap, va + i * PAGE_SIZE);
	for (i = 0; i < LARGE_PAGES; i++)
		first[i] = entry + i * step;
	arm_sync_tt(&first[0]);
	arm_sync_tt(&first[LARGE_PAGES / 2]);
}

static inline pt_entry_t *
pte_group(pt_entry_t *pte)
{
	return (pt_entry_t *)((uintptr_t)pte &
	    ~(LARGE_PAGES * sizeof(pt_entry_t) - 1));
}

/* A small page changed: is its group ready to be a large one? Locked. */
static void
pmap_promote_locked(pmap_t pmap, vm_offset_t va, pt_entry_t *pte)
{
	pt_entry_t small = *pte, *first = pte_group(pte);
	pmap_paddr_t pa = small & ~(LARGE_SIZE - 1);
	unsigned int i;

	if (pmap_large == 0 || pmap == kernel_pmap ||
	    ((va ^ small) & (LARGE_SIZE - 1) & ~PAGE_MASK) != 0 ||
	    !large_allowed(pa))
		return;
	small = pa | (small & PAGE_MASK);
	for (i = 0; i < LARGE_PAGES; i++) {
		if (first[i] != small + i * PAGE_SIZE)
			return;
	}
	pmap_large_made++;
	/* TEX and XN are elsewhere in a large page's entry. */
	pmap_write_group(pmap, va, first, pa | (small & PTE_SAME_BITS) |
	    (small & ARM_PTE_TEX(7)) << 6 | (small & ARM_PTE_XN) << 15 |
	    ARM_PTE_LARGE, 0);
}

static void
pmap_demote_locked(pmap_t pmap, vm_offset_t va, pt_entry_t *pte)
{
	pt_entry_t large = *pte;

	pmap_large_split++;
	pmap_write_group(pmap, va, pte_group(pte),
	    (large & ~(LARGE_SIZE - 1)) | (large & PTE_SAME_BITS) |
	    ((large >> 6) & ARM_PTE_TEX(7)) | ((large >> 15) & ARM_PTE_XN) |
	    ARM_PTE_SMALL, PAGE_SIZE);
}

/* The entry of a small page, for changing it. Locked. */
static inline pt_entry_t *
pmap_pte(pmap_t pmap, vm_offset_t va)
{
	pt_entry_t *pte = pmap_pte_raw(pmap, va);

	if (pte != NULL && pte_large(*pte))
		pmap_demote_locked(pmap, va, pte);
	return pte;
}

/* ---- bootstrap ---- */

static pmap_paddr_t
boot_carve(pmap_paddr_t *next, vm_size_t size, vm_size_t align)
{
	pmap_paddr_t pa = (*next + align - 1) & ~(pmap_paddr_t)(align - 1);

	*next = pa + size;
	if (*next > gPhysBase + gPhysSize)
		panic("arm_vm_init: out of memory carving %u bytes", (unsigned)size);
	bzero((void *)phystokv(pa), size);
	return pa;
}

/*
 * Called once, early, with the MMU running on start.s's table and a
 * current thread set (the lock below disables preemption through it).
 */
void
arm_vm_init(boot_args *args)
{
	pmap_paddr_t next, l2pa, highpa, pvpa;
	vm_offset_t kva_start;
	unsigned int i, nl2;
	pt_entry_t *l2;

	/* Where the Mach-O __TEXT and __PRELINK_TEXT segments ended up. */
	{
		unsigned long text_size;

		etext = (vm_offset_t)getsegdatafromheader(&_mh_execute_header,
		    "__TEXT", &text_size);
		sectPRELINKB = getsegdatafromheader(&_mh_execute_header,
		    "__PRELINK_TEXT", &sectSizePRELINK);
	}

	gVirtBase = args->virtBase;
	gPhysBase = args->physBase;
	gPhysSize = trunc_page(args->memSize);

	/* Keep at least 64 MB of kernel_map. */
	if (gVirtBase + gPhysSize > ARM_KVA_END - 0x04000000u) {
		gPhysSize = ARM_KVA_END - 0x04000000u - gVirtBase;
		gPhysSize &= ~(ARM_SECTION_SIZE - 1);
	}
	window_end = (gVirtBase + gPhysSize + ARM_SECTION_SIZE - 1) & ~(ARM_SECTION_SIZE - 1);
	static_memory_end = window_end;

	mem_size = gPhysSize;
	max_mem = mem_actual = sane_size = gPhysSize;

	simple_lock_init(&pmap_lock_data, 0);
	queue_init(&pmap_list);

	/* Page tables and the pv table, right after what the loader left. */
	next = round_page(args->topOfKernelData);
	kva_start = window_end;
	nl2 = (ARM_KVA_END - kva_start) >> ARM_TT_L1_SHIFT;
	l2pa = boot_carve(&next, nl2 * ARM_TT_L2_SIZE, PAGE_SIZE);
	highpa = boot_carve(&next, ARM_TT_L2_SIZE, ARM_TT_L2_SIZE);
	empty_ttep = boot_carve(&next, ARM_TT_L1_USER_SIZE, ARM_TT_L1_USER_SIZE);
	pvpa = boot_carve(&next, round_page((gPhysSize >> PAGE_SHIFT) * sizeof(pv_head_t)),
	    PAGE_SIZE);
	pv_head_table = (pv_head_t *)phystokv(pvpa);
	/* kernel_map: [kva_start, last page), the last being the copy window. */
	kernel_pv_table = (pv_entry_t *)phystokv(boot_carve(&next,
	    round_page(((ARM_KVA_END - PAGE_SIZE - kva_start) >> PAGE_SHIFT) * sizeof(pv_entry_t)),
	    PAGE_SIZE));
	next = round_page(next);

	kernel_pmap->tte = arm_bootpt;
	kernel_pmap->ttep = (pmap_paddr_t)((vm_offset_t)arm_bootpt - gVirtBase + gPhysBase);
	kernel_pmap->tte_entries = ARM_TT_L1_SIZE / sizeof(tt_entry_t);
	kernel_pmap->asid = PMAP_ASID_KERNEL;
	kernel_pmap->asid_gen = 0;
	kernel_pmap->ref_count = 1;
	kernel_pmap->nx_enabled = FALSE;
	kernel_pmap->stats.resident_count = 0;
	kernel_pmap->stats.wired_count = 0;

	/* The identity mapping start.s made: TTBR1 ignores it from now on. */
	for (i = 0; i < ARM_USER_VA_LIMIT >> ARM_TT_L1_SHIFT; i++)
		arm_bootpt[i] = 0;
	for (i = 0; i < nl2; i++)
		arm_bootpt[(kva_start >> ARM_TT_L1_SHIFT) + i] =
		    (l2pa + i * ARM_TT_L2_SIZE) | ARM_TTE_TYPE_TABLE;
	arm_bootpt[ARM_HIGH_MB >> ARM_TT_L1_SHIFT] = highpa | ARM_TTE_TYPE_TABLE;

	/* The last kernel_map page is the physical copy window. */
	cwin_va = ARM_KVA_END - PAGE_SIZE;
	l2 = (pt_entry_t *)phystokv(l2pa);
	cwin_pte = &l2[(cwin_va - kva_start) >> ARM_TT_L2_SHIFT];

	virtual_avail = kva_start;
	virtual_end = cwin_va;
	avail_start = next;
	avail_end = gPhysBase + gPhysSize;

	/*
	 * Split the address space: TTBR0 below 2 GB, TTBR1 above. TTBCR
	 * first: until it splits, TTBR0 translates the kernel too.
	 */
	arm_dcache_clean_all();
	arm_set_contextidr(0);
	arm_set_ttbr1(kernel_pmap->ttep | ARM_TTBR_ATTR);
	arm_set_ttbcr(1);
	arm_isb();
	arm_set_ttbr0(empty_ttep | ARM_TTBR_ATTR);
	arm_isb();
	arm_tlb_flush_all();
	asid_bitmap[0] = 1;
}

void
pmap_virtual_space(vm_offset_t *startp, vm_offset_t *endp)
{
	*startp = virtual_avail;
	*endp = virtual_end;
}

unsigned int
pmap_free_pages(void)
{
	return (unsigned int)((avail_end - avail_start) >> PAGE_SHIFT);
}

boolean_t
pmap_next_page(ppnum_t *pnum)
{
	if (avail_start >= avail_end)
		return FALSE;
	*pnum = (ppnum_t)atop(avail_start);
	avail_start += PAGE_SIZE;
	return TRUE;
}

boolean_t
pmap_next_page_hi(ppnum_t *pnum)
{
	return pmap_next_page(pnum);
}

boolean_t
pmap_valid_page(ppnum_t pn)
{
	return pmap_phys_in_window(ptoa(pn), PAGE_SIZE);
}

/* Core dumps may read any mapped page; NX does not hide it from the dumper. */
boolean_t
coredumpok(vm_map_t map, vm_offset_t va)
{
	(void)map;
	(void)va;
	return TRUE;
}

void
pmap_init(void)
{
	pmap_zone = zinit(sizeof(struct pmap), 400 * sizeof(struct pmap), 4096, "pmap");
	pv_zone = zinit(sizeof(pv_entry_t), 10000 * sizeof(pv_entry_t), 4096, "pv_list");
	zone_change(pv_zone, Z_NOENCRYPT, TRUE);
	(void)PE_parse_boot_argn("largepages", &pmap_large, sizeof(pmap_large));
	pmap_initialized = TRUE;
}

/* The pv free list fills from unmapping; nothing to prime or adjust. */
void
mapping_free_prime(void)
{
}

void
mapping_adjust(void)
{
}

/* ---- address translation ---- */

vm_offset_t
phystokv(pmap_paddr_t pa)
{
	if (!pmap_phys_in_window(pa, 1))
		panic("phystokv: %08x is outside the RAM window", pa);
	return (vm_offset_t)(pa - gPhysBase) + gVirtBase;
}

ppnum_t
pmap_find_phys(pmap_t pmap, addr64_t va64)
{
	vm_offset_t va = (vm_offset_t)va64;
	tt_entry_t *tte, t;
	pt_entry_t *pte;

	if (pmap == PMAP_NULL || va64 >> 32)
		return 0;
	tte = pmap_tte(pmap, va);
	if (tte == NULL)
		return 0;
	t = *tte;
	if ((t & ARM_TTE_TYPE_MASK) == ARM_TTE_TYPE_SECTION)
		return (ppnum_t)atop((t & ARM_TTE_SECTION_MASK) | (va & ~ARM_TTE_SECTION_MASK));
	pte = pmap_pte_raw(pmap, va);
	if (pte == NULL || !pte_valid(*pte))
		return 0;
	return (ppnum_t)atop(pte_pa(*pte, va));
}

addr64_t
kvtophys(vm_offset_t va)
{
	ppnum_t pn;

	if (va >= gVirtBase && va - gVirtBase < gPhysSize)
		return (addr64_t)(va - gVirtBase + gPhysBase);
	pn = pmap_find_phys(kernel_pmap, va);
	if (pn == 0)
		return 0;
	return ((addr64_t)pn << PAGE_SHIFT) | (va & PAGE_MASK);
}

vm_offset_t
pmap_extract(pmap_t pmap, vm_map_offset_t va)
{
	ppnum_t pn = pmap_find_phys(pmap, va);

	return pn ? (vm_offset_t)ptoa(pn) | ((vm_offset_t)va & PAGE_MASK) : 0;
}

vm_offset_t
ml_static_ptovirt(vm_offset_t paddr)
{
	return phystokv(paddr);
}

vm_offset_t
ml_vtophys(vm_offset_t vaddr)
{
	return (vm_offset_t)kvtophys(vaddr);
}

/* ---- pmaps ---- */

static vm_offset_t	tt1_cache[8];	/* freed user first-level tables */
static unsigned int	tt1_cache_count;

static tt_entry_t *
tt1_alloc(void)
{
	vm_offset_t va = 0;

	PMAP_LOCK();
	if (tt1_cache_count > 0)
		va = tt1_cache[--tt1_cache_count];
	PMAP_UNLOCK();
	if (va == 0 && kmem_alloc_contig(kernel_map, &va, ARM_TT_L1_USER_SIZE, 0, 0,
	    (ARM_TT_L1_USER_SIZE >> PAGE_SHIFT) - 1, KMA_KOBJECT) != KERN_SUCCESS)
		return NULL;
	if (kvtophys(va) & (ARM_TT_L1_USER_SIZE - 1))
		panic("tt1_alloc: table at %08x not 8 KB aligned", (uint32_t)kvtophys(va));
	bzero((void *)va, ARM_TT_L1_USER_SIZE);
	arm_dcache_clean_range(va, ARM_TT_L1_USER_SIZE);
	return (tt_entry_t *)va;
}

static void
tt1_free(tt_entry_t *tte)
{
	PMAP_LOCK();
	if (tt1_cache_count < sizeof(tt1_cache) / sizeof(tt1_cache[0])) {
		tt1_cache[tt1_cache_count++] = (vm_offset_t)tte;
		tte = NULL;
	}
	PMAP_UNLOCK();
	if (tte != NULL)
		kmem_free(kernel_map, (vm_offset_t)tte, ARM_TT_L1_USER_SIZE);
}

/*
 * Make sure a user pmap has its first-level table. The table is created
 * lazily so that a pmap made and destroyed before any mapping (task_init's
 * throwaway kernel-task map) never needs kernel memory or current_task().
 */
static kern_return_t
pmap_ensure_tte(pmap_t pmap)
{
	if (pmap->tte != NULL)
		return KERN_SUCCESS;
	pmap->tte = tt1_alloc();
	if (pmap->tte == NULL)
		return KERN_RESOURCE_SHORTAGE;
	pmap->ttep = (pmap_paddr_t)kvtophys((vm_offset_t)pmap->tte);
	if (arm_active_pmap == pmap) {
		uint32_t s = arm_disable_interrupts();

		arm_set_ttbr0(pmap->ttep | ARM_TTBR_ATTR);
		arm_isb();
		arm_tlb_flush_all();
		arm_restore_interrupts(s);
	}
	return KERN_SUCCESS;
}

pmap_t
pmap_create(vm_map_size_t size, __unused boolean_t is_64bit)
{
	pmap_t p;

	if (size != 0)
		return PMAP_NULL;
	/*
	 * User page-table pages are held in one vm_object. Its allocation
	 * needs zone_map, which only exists after zone_init(), so make it
	 * on the first user pmap rather than in pmap_init().
	 */
	if (pmap_tt_object == VM_OBJECT_NULL)
		pmap_tt_object = vm_object_allocate((vm_object_size_t)(gPhysBase + gPhysSize));
	p = (pmap_t)zalloc(pmap_zone);
	if (p == PMAP_NULL)
		return PMAP_NULL;
	bzero(p, sizeof(*p));
	/*
	 * The L1 table is made on the first mapping (pmap_expand). Creating
	 * it here would call kmem_alloc_contig() -> vm_map_wire() before
	 * the first task exists, and vm_fault_enter() needs current_task().
	 */
	p->tte = NULL;
	p->ttep = 0;
	p->tte_entries = ARM_TT_L1_USER_SIZE / sizeof(tt_entry_t);
	p->ref_count = 1;
	p->nx_enabled = TRUE;
	PMAP_LOCK();
	queue_enter(&pmap_list, p, pmap_t, pmaps);
	PMAP_UNLOCK();
	return p;
}

void
pmap_reference(pmap_t pmap)
{
	if (pmap == PMAP_NULL || pmap == kernel_pmap)
		return;
	PMAP_LOCK();
	pmap->ref_count++;
	PMAP_UNLOCK();
}

static void
tt2_page_free(pmap_paddr_t pa)
{
	vm_page_t m;

	vm_object_lock(pmap_tt_object);
	m = vm_page_lookup(pmap_tt_object, (vm_object_offset_t)pa);
	if (m == VM_PAGE_NULL)
		panic("tt2_page_free: page-table page %08x not in its object", pa);
	VM_PAGE_FREE(m);
	vm_object_unlock(pmap_tt_object);
}

void
pmap_destroy(pmap_t pmap)
{
	unsigned int g;
	int refs;
	uint32_t s;

	if (pmap == PMAP_NULL || pmap == kernel_pmap)
		return;
	PMAP_LOCK();
	refs = --pmap->ref_count;
	PMAP_UNLOCK();
	if (refs > 0)
		return;
	if (refs < 0)
		panic("pmap_destroy: pmap %p over-released", pmap);

	if (pmap->stats.resident_count != 0) {
		printf("pmap_destroy: pmap %p still has %d pages; removing\n",
		    pmap, pmap->stats.resident_count);
		pmap_remove(pmap, 0, ARM_USER_VA_LIMIT);
	}

	s = arm_disable_interrupts();
	if (arm_active_pmap == pmap)
		pmap_switch(kernel_pmap);
	if (pmap_has_tlb(pmap)) {
		arm_tlb_flush_asid(pmap->asid);
		asid_bitmap[pmap->asid / 32] &= ~(1u << (pmap->asid % 32));
	}
	arm_restore_interrupts(s);

	PMAP_LOCK();
	queue_remove(&pmap_list, pmap, pmap_t, pmaps);
	PMAP_UNLOCK();

	/* Coarse-table pages: one per group, unless it is another pmap's. */
	if (pmap->tte != NULL) {
		for (g = 0; g < PMAP_USER_GROUPS; g++) {
			tt_entry_t t = pmap->tte[g * 4];

			if ((t & ARM_TTE_TYPE_MASK) != ARM_TTE_TYPE_TABLE)
				continue;
			if (pmap_group_nested(pmap, g * PMAP_NEST_GRAIN))
				continue;
			tt2_page_free(t & ARM_TTE_TABLE_MASK & ~PAGE_MASK);
		}
		tt1_free(pmap->tte);
	}
	zfree(pmap_zone, pmap);
}

/*
 * Give a user pmap the coarse tables for va's group. May block unless
 * PMAP_OPTIONS_NOWAIT.
 */
static kern_return_t
pmap_expand(pmap_t pmap, vm_offset_t va, unsigned int options)
{
	vm_page_t m;
	pmap_paddr_t pa;
	unsigned int i, first;
	boolean_t used;

	if (pmap == kernel_pmap)
		panic("pmap_expand: kernel address %08x has no page table", va);
	if (pmap_ensure_tte(pmap) != KERN_SUCCESS)
		return KERN_RESOURCE_SHORTAGE;
	while ((m = vm_page_grab()) == VM_PAGE_NULL) {
		if (options & PMAP_OPTIONS_NOWAIT)
			return KERN_RESOURCE_SHORTAGE;
		VM_PAGE_WAIT();
	}
	pa = (pmap_paddr_t)ptoa(m->phys_page);
	bzero((void *)phystokv(pa), PAGE_SIZE);
	arm_dcache_clean_range(phystokv(pa), PAGE_SIZE);

	vm_page_lockspin_queues();
	vm_page_wire(m);
	vm_page_unlock_queues();
	vm_object_lock(pmap_tt_object);
	vm_page_insert(m, pmap_tt_object, (vm_object_offset_t)pa);
	vm_object_unlock(pmap_tt_object);

	first = (va_group(va) * PMAP_NEST_GRAIN) >> ARM_TT_L1_SHIFT;
	PMAP_LOCK();
	used = ((pmap->tte[first] & ARM_TTE_TYPE_MASK) == ARM_TTE_TYPE_FAULT);
	if (used) {
		for (i = 0; i < 4; i++) {
			pmap->tte[first + i] = (pa + i * ARM_TT_L2_SIZE) | ARM_TTE_TYPE_TABLE;
			arm_sync_tt(&pmap->tte[first + i]);
		}
	}
	PMAP_UNLOCK();
	if (!used)		/* someone else expanded it while we waited */
		tt2_page_free(pa);
	return KERN_SUCCESS;
}

/*
 * Remove the mapping at pte (pmap, va). Locked. The pv entry goes back to
 * the free list.
 */
static void
pmap_remove_pte_locked(pmap_t pmap, vm_offset_t va, pt_entry_t *pte, boolean_t flush)
{
	pt_entry_t old = *pte;
	pmap_paddr_t pa;
	pv_entry_t *pv, **link;

	if (!pte_valid(old))
		return;
	*pte = 0;
	arm_sync_tt(pte);
	if (flush)
		pmap_tlb_flush_page(pmap, va);
	pmap->stats.resident_count--;

	pa = old & ARM_PTE_PAGE_MASK;
	if (!pa_managed(pa))
		return;
	pv = pv_find_locked(pv_head(pa), pmap, va, &link);
	if (pv == NULL)
		panic("pmap_remove: no pv for pmap %p va %08x pa %08x", pmap, va, pa);
	if (pv->va_flags & PV_WIRED)
		pmap->stats.wired_count--;
	*link = pv->next;
	pv_free_locked(pv);
}

static void
pmap_check_va(pmap_t pmap, vm_offset_t va, const char *what)
{
	if (pmap == kernel_pmap) {
		if (va < virtual_avail || va >= virtual_end)
			panic("%s: kernel address %08x is outside kernel_map", what, va);
	} else if (va >= ARM_USER_VA_LIMIT) {
		panic("%s: user address %08x out of range", what, va);
	} else if (pmap_group_nested(pmap, va)) {
		panic("%s: address %08x is nested in pmap %p", what, va, pmap);
	}
}

kern_return_t
pmap_enter_options(pmap_t pmap, vm_map_offset_t v, ppnum_t pn, vm_prot_t prot,
    unsigned int flags, boolean_t wired, unsigned int options)
{
	vm_offset_t va = (vm_offset_t)trunc_page_64(v);
	pmap_paddr_t pa = (pmap_paddr_t)ptoa(pn);
	boolean_t managed = pa_managed(pa);
	unsigned int pvflags, memtype;
	pv_entry_t *pv_new = NULL, *pv;
	pt_entry_t *pte, old;
	pv_head_t *h = NULL;
	uint32_t attr;
	boolean_t isync = FALSE;
	kern_return_t kr;

	if (pmap == PMAP_NULL)
		return KERN_SUCCESS;
	pmap_check_va(pmap, va, "pmap_enter");

	pvflags = (wired ? PV_WIRED : 0) | ((prot & VM_PROT_WRITE) ? PV_W : 0) |
	    ((prot & VM_PROT_EXECUTE) ? PV_X : 0);
	memtype = memtype_bits(pa, flags);

	if (managed) {
		if (pmap == kernel_pmap) {
			pv_new = &kernel_pv_table[(va - virtual_avail) >> PAGE_SHIFT];
		} else {
			if (!pmap_initialized)
				panic("pmap_enter: user mapping before pmap_init");
			pv_new = pv_get(options);
			if (pv_new == NULL)
				return KERN_RESOURCE_SHORTAGE;
		}
	}

	for (;;) {
		PMAP_LOCK();
		pte = pmap_pte(pmap, va);
		if (pte != NULL)
			break;
		PMAP_UNLOCK();
		kr = pmap_expand(pmap, va, options);
		if (kr != KERN_SUCCESS) {
			if (pv_new != NULL) {
				PMAP_LOCK();
				pv_free_locked(pv_new);
				PMAP_UNLOCK();
			}
			return kr;
		}
	}

	old = *pte;
	if (pte_valid(old) && (old & ARM_PTE_PAGE_MASK) != pa) {
		pmap_remove_pte_locked(pmap, va, pte, TRUE);
		old = 0;
	}

	if (managed) {
		h = pv_head(pa);
		pv = pte_valid(old) ? pv_find_locked(h, pmap, va, NULL) : NULL;
		if (pv == NULL) {
			pv = pv_new;
			pv_new = NULL;
			pv->pmap = pmap;
			pv->next = h->list;
			h->list = pv;
			pv->va_flags = va;
		} else if (pv->va_flags & PV_WIRED) {
			pmap->stats.wired_count--;
		}
		pv->va_flags = va | pvflags;
		if (wired)
			pmap->stats.wired_count++;
		/* The VM enters a page because it is being used. */
		h->attr |= PA_REF;
		if (!mapping_emulated(pmap, pvflags))
			h->attr |= attr_implied(pvflags);
		if (pvflags & PV_W)
			h->attr &= ~PA_ISYNC;	/* may change under us */
		attr = h->attr;
		if (pmap != kernel_pmap && (pvflags & PV_X) && !(attr & PA_ISYNC)) {
			h->attr |= PA_ISYNC;
			isync = TRUE;
		}
	} else {
		attr = PA_REF | PA_MOD;
	}

	if (!pte_valid(old))
		pmap->stats.resident_count++;
	*pte = pte_build(pmap, pa, pvflags, attr, memtype);
	arm_sync_tt(pte);
	if (pte_valid(old))
		pmap_tlb_flush_page(pmap, va);
	pmap_promote_locked(pmap, va, pte);
	if (pv_new != NULL)
		pv_free_locked(pv_new);
	PMAP_UNLOCK();

	/* New user code: make the instruction side see it. */
	if (isync) {
		arm_dcache_clean_range(phystokv(pa), PAGE_SIZE);
		arm_icache_inval_all();
	}
	return KERN_SUCCESS;
}

void
pmap_enter(pmap_t pmap, vm_map_offset_t v, ppnum_t pn, vm_prot_t prot,
    unsigned int flags, boolean_t wired)
{
	(void)pmap_enter_options(pmap, v, pn, prot, flags, wired, 0);
}

/* Visit every page-table entry in [s, e), skipping nested groups. Locked. */
#define PMAP_FOR_RANGE(pmap, s, e, va, pte, body) do {				\
	vm_offset_t __end = (e), __next;					\
	for (va = (s); va < __end; va = __next) {				\
		__next = (va & ~(ARM_SECTION_SIZE - 1)) + ARM_SECTION_SIZE;	\
		if (__next > __end || __next == 0)				\
			__next = __end;						\
		if (pmap_tte(pmap, va) == NULL)					\
			break;							\
		if (pmap_group_nested(pmap, va) ||				\
		    (pte = pmap_pte_raw(pmap, va)) == NULL)			\
			continue;						\
		for (; va < __next; va += PAGE_SIZE, pte++) {			\
			if (pte_large(*pte))					\
				pmap_demote_locked(pmap, va, pte);		\
			if (pte_valid(*pte)) { body; }				\
		}							\
	}									\
} while (0)

/* [s, e) as 32-bit addresses within what pmap translates. */
static void
pmap_clip_range(pmap_t pmap, vm_map_offset_t s, vm_map_offset_t e,
    vm_offset_t *sp, vm_offset_t *ep)
{
	/* The kernel stops below the top megabyte (vectors). */
	vm_map_offset_t limit = (pmap == kernel_pmap) ? ARM_HIGH_MB : ARM_USER_VA_LIMIT;

	if (e > limit)
		e = limit;
	if (s > e)
		s = e;
	*sp = (vm_offset_t)trunc_page_64(s);
	*ep = (vm_offset_t)round_page_64(e);
}

void
pmap_remove(pmap_t pmap, vm_map_offset_t s, vm_map_offset_t e)
{
	vm_offset_t start, end, va;
	pt_entry_t *pte;

	if (pmap == PMAP_NULL || s >= e)
		return;
	pmap_clip_range(pmap, s, e, &start, &end);
	PMAP_LOCK();
	PMAP_FOR_RANGE(pmap, start, end, va, pte,
	    pmap_remove_pte_locked(pmap, va, pte, TRUE));
	PMAP_UNLOCK();
}

/* Rebuild a managed mapping's entry after its flags or page attributes changed. */
static void
pmap_rebuild_locked(pv_entry_t *pv, pmap_paddr_t pa, uint32_t attr)
{
	pt_entry_t *pte = pmap_pte(pv->pmap, PV_VA(pv)), npte;

	if (pte == NULL || !pte_valid(*pte))
		panic("pmap: pv %p (pmap %p va %08x) has no mapping", pv, pv->pmap, PV_VA(pv));
	npte = pte_build(pv->pmap, pa, pv->va_flags, attr, *pte & ARM_PTE_MEM_MASK);
	if (npte != *pte) {
		*pte = npte;
		arm_sync_tt(pte);
		pmap_tlb_flush_page(pv->pmap, PV_VA(pv));
	}
}

void
pmap_protect(pmap_t pmap, vm_map_offset_t s, vm_map_offset_t e, vm_prot_t prot)
{
	vm_offset_t start, end, va;
	pt_entry_t *pte;
	unsigned int keep;

	if (pmap == PMAP_NULL || s >= e)
		return;
	if (!(prot & VM_PROT_READ)) {
		pmap_remove(pmap, s, e);
		return;
	}
	keep = ((prot & VM_PROT_WRITE) ? PV_W : 0) | ((prot & VM_PROT_EXECUTE) ? PV_X : 0) |
	    PV_WIRED;
	pmap_clip_range(pmap, s, e, &start, &end);
	PMAP_LOCK();
	PMAP_FOR_RANGE(pmap, start, end, va, pte, {
		pmap_paddr_t pa = *pte & ARM_PTE_PAGE_MASK;
		pv_entry_t *pv = pa_managed(pa) ? pv_find_locked(pv_head(pa), pmap, va, NULL) : NULL;

		if (pv != NULL) {
			pv->va_flags &= ~PAGE_MASK | keep;
			pmap_rebuild_locked(pv, pa, pv_head(pa)->attr);
		} else {
			/* Unmanaged: keep the cache bits, recompute the rest. */
			unsigned int f = ((*pte & ARM_PTE_AP_MASK) == ARM_PTE_AP_RW ||
			    (*pte & ARM_PTE_AP_MASK) == ARM_PTE_AP_KRW) ? PV_W : 0;
			f |= (*pte & ARM_PTE_XN) ? 0 : PV_X;
			*pte = pte_build(pmap, pa, (f & keep) | PV_WIRED, PA_REF | PA_MOD,
			    *pte & ARM_PTE_MEM_MASK);
			arm_sync_tt(pte);
			pmap_tlb_flush_page(pmap, va);
		}
	});
	PMAP_UNLOCK();
}

void
pmap_page_protect(ppnum_t pn, vm_prot_t prot)
{
	pmap_paddr_t pa = (pmap_paddr_t)ptoa(pn);
	pv_head_t *h;
	pv_entry_t *pv;

	if (!pa_managed(pa))
		return;
	h = pv_head(pa);
	PMAP_LOCK();
	if (!(prot & VM_PROT_READ)) {
		while ((pv = h->list) != NULL) {
			pt_entry_t *pte = pmap_pte(pv->pmap, PV_VA(pv));

			if (pte == NULL)
				panic("pmap_page_protect: pv %p has no page table", pv);
			pmap_remove_pte_locked(pv->pmap, PV_VA(pv), pte, TRUE);
		}
	} else if (!(prot & VM_PROT_WRITE)) {
		for (pv = h->list; pv != NULL; pv = pv->next) {
			pv->va_flags &= ~PV_W;
			if (!(prot & VM_PROT_EXECUTE))
				pv->va_flags &= ~PV_X;
			pmap_rebuild_locked(pv, pa, h->attr);
		}
	}
	PMAP_UNLOCK();
}

static unsigned int
refmod_of(uint32_t attr)
{
	return ((attr & PA_REF) ? VM_MEM_REFERENCED : 0) |
	    ((attr & PA_MOD) ? VM_MEM_MODIFIED : 0);
}

unsigned int
pmap_get_refmod(ppnum_t pn)
{
	pmap_paddr_t pa = (pmap_paddr_t)ptoa(pn);

	return pa_managed(pa) ? refmod_of(pv_head(pa)->attr) : 0;
}

unsigned int
pmap_disconnect(ppnum_t pn)
{
	pmap_page_protect(pn, VM_PROT_NONE);
	return pmap_get_refmod(pn);
}

/*
 * Clear reference and/or modify. Emulated mappings are narrowed so the
 * next access is noticed; unemulated ones put their bits straight back.
 */
void
pmap_clear_refmod(ppnum_t pn, unsigned int mask)
{
	pmap_paddr_t pa = (pmap_paddr_t)ptoa(pn);
	uint32_t clear = ((mask & VM_MEM_REFERENCED) ? PA_REF : 0) |
	    ((mask & VM_MEM_MODIFIED) ? PA_MOD : 0);
	pv_head_t *h;
	pv_entry_t *pv;

	if (!pa_managed(pa) || clear == 0)
		return;
	h = pv_head(pa);
	PMAP_LOCK();
	h->attr &= ~clear;
	for (pv = h->list; pv != NULL; pv = pv->next) {
		if (!mapping_emulated(pv->pmap, pv->va_flags))
			h->attr |= attr_implied(pv->va_flags) & clear;
	}
	for (pv = h->list; pv != NULL; pv = pv->next) {
		if (mapping_emulated(pv->pmap, pv->va_flags))
			pmap_rebuild_locked(pv, pa, h->attr);
	}
	PMAP_UNLOCK();
}

void
pmap_clear_modify(ppnum_t pn)
{
	pmap_clear_refmod(pn, VM_MEM_MODIFIED);
}

void
pmap_clear_reference(ppnum_t pn)
{
	pmap_clear_refmod(pn, VM_MEM_REFERENCED);
}

boolean_t
pmap_is_modified(ppnum_t pn)
{
	return (pmap_get_refmod(pn) & VM_MEM_MODIFIED) != 0;
}

boolean_t
pmap_is_referenced(ppnum_t pn)
{
	return (pmap_get_refmod(pn) & VM_MEM_REFERENCED) != 0;
}

static void
pa_set_attr(pmap_paddr_t pa, uint32_t bits)
{
	if (!pa_managed(pa))
		return;
	PMAP_LOCK();
	pv_head(pa)->attr |= bits;
	if (bits & PA_MOD)
		pv_head(pa)->attr &= ~PA_ISYNC;
	PMAP_UNLOCK();
}

void
pmap_set_modify(ppnum_t pn)
{
	pa_set_attr((pmap_paddr_t)ptoa(pn), PA_MOD);
}

void
mapping_set_mod(ppnum_t pn)
{
	pa_set_attr((pmap_paddr_t)ptoa(pn), PA_MOD);
}

/*
 * The abort handler's first stop for an access to a user address that
 * faulted (from user mode, or the kernel copying in or out).
 */
kern_return_t
arm_fast_fault(pmap_t pmap, vm_map_offset_t v, vm_prot_t fault_type,
    __unused boolean_t from_user)
{
	vm_offset_t va = (vm_offset_t)trunc_page_64(v);
	pt_entry_t *pte;
	pmap_paddr_t pa;
	pv_entry_t *pv;
	pv_head_t *h;
	kern_return_t kr = KERN_FAILURE;

	if (pmap == PMAP_NULL || pmap == kernel_pmap || v >= ARM_USER_VA_LIMIT)
		return KERN_FAILURE;
	PMAP_LOCK();
	pte = pmap_pte(pmap, va);
	if (pte == NULL || !pte_valid(*pte))
		goto out;
	pa = *pte & ARM_PTE_PAGE_MASK;
	if (!pa_managed(pa))
		goto out;
	h = pv_head(pa);
	pv = pv_find_locked(h, pmap, va, NULL);
	if (pv == NULL || !mapping_emulated(pmap, pv->va_flags))
		goto out;
	if ((fault_type & VM_PROT_WRITE) && !(pv->va_flags & PV_W))
		goto out;
	if ((fault_type & VM_PROT_EXECUTE) && !(pv->va_flags & PV_X) && pmap->nx_enabled)
		goto out;
	h->attr |= PA_REF;
	if (fault_type & VM_PROT_WRITE)
		h->attr = (h->attr | PA_MOD) & ~PA_ISYNC;
	{
		pt_entry_t npte = pte_build(pmap, pa, pv->va_flags, h->attr,
		    *pte & ARM_PTE_MEM_MASK);
		if (npte != *pte) {
			*pte = npte;
			arm_sync_tt(pte);
			pmap_tlb_flush_page(pmap, va);
			pmap_promote_locked(pmap, va, pte);
			kr = KERN_SUCCESS;
		}
	}
out:
	PMAP_UNLOCK();
	return kr;
}

void
pmap_change_wiring(pmap_t pmap, vm_map_offset_t v, boolean_t wired)
{
	vm_offset_t va = (vm_offset_t)trunc_page_64(v);
	pt_entry_t *pte;
	pmap_paddr_t pa;
	pv_entry_t *pv;

	if (pmap == PMAP_NULL)
		return;
	PMAP_LOCK();
	pte = pmap_pte(pmap, va);
	if (pte == NULL || !pte_valid(*pte))
		panic("pmap_change_wiring: pmap %p va %08x not mapped", pmap, va);
	pa = *pte & ARM_PTE_PAGE_MASK;
	pv = pa_managed(pa) ? pv_find_locked(pv_head(pa), pmap, va, NULL) : NULL;
	if (pv != NULL && (!(pv->va_flags & PV_WIRED)) != (!wired)) {
		if (wired) {
			pv->va_flags |= PV_WIRED;
			pmap->stats.wired_count++;
			pv_head(pa)->attr |= attr_implied(pv->va_flags);
		} else {
			pv->va_flags &= ~PV_WIRED;
			pmap->stats.wired_count--;
		}
		pmap_rebuild_locked(pv, pa, pv_head(pa)->attr);
	}
	PMAP_UNLOCK();
}

void
pmap_pageable(__unused pmap_t pmap, __unused vm_map_offset_t start,
    __unused vm_map_offset_t end, __unused boolean_t pageable)
{
}

boolean_t
pmap_verify_free(ppnum_t pn)
{
	pmap_paddr_t pa = (pmap_paddr_t)ptoa(pn);

	return !pa_managed(pa) || pv_head(pa)->list == NULL;
}

void
pmap_disable_NX(pmap_t pmap)
{
	pmap->nx_enabled = FALSE;
}

/* ---- switching address spaces ---- */

void
pmap_switch(pmap_t pmap)
{
	uint32_t s = arm_disable_interrupts();

	if (pmap == PMAP_NULL || pmap == kernel_pmap) {
		if (arm_active_pmap != NULL) {
			arm_set_contextidr(PMAP_ASID_KERNEL);
			arm_isb();
			arm_set_ttbr0(empty_ttep | ARM_TTBR_ATTR);
			arm_isb();
			arm_active_pmap = NULL;
		}
	} else {
		pmap_asid_assign(pmap);
		if (arm_active_pmap != pmap) {
			/*
			 * Through the reserved ASID, so no walk mixes the new
			 * table with the old ASID or the other way round.
			 */
			arm_set_contextidr(PMAP_ASID_KERNEL);
			arm_isb();
			arm_set_ttbr0((pmap->ttep != 0 ? pmap->ttep : empty_ttep) |
			    ARM_TTBR_ATTR);
			arm_isb();
			arm_set_contextidr(pmap->asid);
			arm_isb();
			arm_active_pmap = pmap;
		}
	}
	arm_restore_interrupts(s);
}

/* ---- nesting (the shared region) ---- */

kern_return_t
pmap_nest(pmap_t grand, pmap_t subord, addr64_t vstart, addr64_t nstart, uint64_t size)
{
	vm_offset_t va;
	unsigned int g, i, first;
	pmap_paddr_t old;
	kern_return_t kr;

	if (vstart != nstart || size == 0 || ((vstart | size) & (PMAP_NEST_GRAIN - 1)) ||
	    vstart + size > ARM_USER_VA_LIMIT || grand == kernel_pmap || subord == kernel_pmap)
		return KERN_INVALID_VALUE;

	if (pmap_ensure_tte(grand) != KERN_SUCCESS)
		return KERN_RESOURCE_SHORTAGE;

	/* The shared pmap gets all its tables now: later ones wouldn't be seen. */
	for (va = (vm_offset_t)vstart; va < vstart + size; va += PMAP_NEST_GRAIN) {
		while (pmap_tte(subord, va) == NULL ||
		    (*pmap_tte(subord, va) & ARM_TTE_TYPE_MASK) != ARM_TTE_TYPE_TABLE) {
			kr = pmap_expand(subord, va, 0);
			if (kr != KERN_SUCCESS)
				return kr;
		}
	}

	PMAP_LOCK();
	subord->is_nested = TRUE;
	for (va = (vm_offset_t)vstart; va < vstart + size; va += PMAP_NEST_GRAIN) {
		g = va_group(va);
		first = va >> ARM_TT_L1_SHIFT;
		if (pmap_group_nested(grand, va))
			continue;
		old = 0;
		if ((grand->tte[first] & ARM_TTE_TYPE_MASK) != ARM_TTE_TYPE_FAULT) {
			/* Its own tables here must be empty; they are freed below. */
			pt_entry_t *l2;

			old = grand->tte[first] & ARM_TTE_TABLE_MASK & ~PAGE_MASK;
			l2 = (pt_entry_t *)phystokv(old);
			for (i = 0; i < PAGE_SIZE / sizeof(pt_entry_t); i++)
				if (pte_valid(l2[i]))
					panic("pmap_nest: pmap %p has mappings at %08x", grand, va);
		}
		for (i = 0; i < 4; i++) {
			grand->tte[first + i] = subord->tte[first + i];
			arm_sync_tt(&grand->tte[first + i]);
		}
		grand->nested_groups[g / 32] |= 1u << (g % 32);
		if (old != 0) {
			pmap_tlb_flush_pmap(grand);
			PMAP_UNLOCK();
			tt2_page_free(old);
			PMAP_LOCK();
		}
	}
	pmap_tlb_flush_pmap(grand);
	PMAP_UNLOCK();
	return KERN_SUCCESS;
}

kern_return_t
pmap_unnest(pmap_t grand, addr64_t vaddr, uint64_t size)
{
	vm_offset_t va, end;
	unsigned int g, i, first;

	if (grand == PMAP_NULL || grand == kernel_pmap)
		return KERN_INVALID_ARGUMENT;
	if (grand->tte == NULL)
		return KERN_SUCCESS;
	va = (vm_offset_t)(vaddr & ~(uint64_t)(PMAP_NEST_GRAIN - 1));
	end = (vaddr + size >= ARM_USER_VA_LIMIT) ? ARM_USER_VA_LIMIT :
	    (vm_offset_t)((vaddr + size + PMAP_NEST_GRAIN - 1) & ~(uint64_t)(PMAP_NEST_GRAIN - 1));
	PMAP_LOCK();
	for (; va < end; va += PMAP_NEST_GRAIN) {
		if (!pmap_group_nested(grand, va))
			continue;
		g = va_group(va);
		first = va >> ARM_TT_L1_SHIFT;
		for (i = 0; i < 4; i++) {
			grand->tte[first + i] = 0;
			arm_sync_tt(&grand->tte[first + i]);
		}
		grand->nested_groups[g / 32] &= ~(1u << (g % 32));
	}
	pmap_tlb_flush_pmap(grand);
	PMAP_UNLOCK();
	return KERN_SUCCESS;
}

/* Widen an unnest to whole groups where it cuts through nested ones. */
boolean_t
pmap_adjust_unnest_parameters(pmap_t p, vm_map_offset_t *s, vm_map_offset_t *e)
{
	boolean_t changed = FALSE;

	if (*s < ARM_USER_VA_LIMIT && pmap_group_nested(p, (vm_offset_t)*s) &&
	    (*s & (PMAP_NEST_GRAIN - 1))) {
		*s &= ~(vm_map_offset_t)(PMAP_NEST_GRAIN - 1);
		changed = TRUE;
	}
	if (*e < ARM_USER_VA_LIMIT && pmap_group_nested(p, (vm_offset_t)*e) &&
	    (*e & (PMAP_NEST_GRAIN - 1))) {
		*e = (*e + PMAP_NEST_GRAIN) & ~(vm_map_offset_t)(PMAP_NEST_GRAIN - 1);
		changed = TRUE;
	}
	return changed;
}

/* ---- the top megabyte: vectors ---- */

void
pmap_map_high_page(vm_offset_t va, ppnum_t pn, boolean_t user_ro)
{
	pt_entry_t *pte;

	if (va < ARM_HIGH_MB)
		panic("pmap_map_high_page: %08x is below the top megabyte", va);
	pte = pmap_pte(kernel_pmap, va);
	*pte = (ptoa(pn) & ARM_PTE_PAGE_MASK) | ARM_PTE_SMALL | ARM_PTE_MEM_WB |
	    (user_ro ? ARM_PTE_AP_RO : ARM_PTE_AP_KRW);
	arm_sync_tt(pte);
	arm_tlb_flush_mva(va, 0);
}

/* ---- kernel helpers ---- */

vm_offset_t
pmap_map(vm_offset_t va, vm_offset_t spa, vm_offset_t epa, vm_prot_t prot,
    unsigned int flags)
{
	vm_offset_t v = va;

	for (; spa < epa; spa += PAGE_SIZE, v += PAGE_SIZE)
		pmap_enter(kernel_pmap, v, (ppnum_t)atop(spa), prot, flags, TRUE);
	return v;
}

vm_offset_t
pmap_map_bd(vm_offset_t va, vm_offset_t spa, vm_offset_t epa, vm_prot_t prot)
{
	return pmap_map(va, spa, epa, prot, VM_WIMG_IO);
}

void
pmap_map_block(pmap_t pmap, addr64_t va, ppnum_t pa, uint32_t size, vm_prot_t prot,
    int attr, __unused unsigned int flags)
{
	uint32_t i;

	for (i = 0; i < size; i++)
		pmap_enter(pmap, va + ptoa_64(i), pa + i, prot, (unsigned int)attr, TRUE);
}

unsigned int
pmap_cache_attributes(ppnum_t pn)
{
	return pmap_valid_page(pn) ? VM_WIMG_COPYBACK : VM_WIMG_IO;
}

void
pmap_sync_page_data_phys(ppnum_t pn)
{
	if (!pmap_valid_page(pn))
		return;
	arm_dcache_clean_range(phystokv(ptoa(pn)), PAGE_SIZE);
	arm_icache_inval_all();
}

void
pmap_sync_page_attributes_phys(ppnum_t pn)
{
	if (!pmap_valid_page(pn))
		return;
	arm_dcache_flush_range(phystokv(ptoa(pn)), PAGE_SIZE);
	arm_icache_inval_all();
}

kern_return_t
pmap_attribute_cache_sync(ppnum_t pn, vm_size_t size,
    __unused vm_machine_attribute_t attribute,
    __unused vm_machine_attribute_val_t *value)
{
	vm_size_t done;

	for (done = 0; done < size; done += PAGE_SIZE, pn++)
		pmap_sync_page_attributes_phys(pn);
	return KERN_SUCCESS;
}

kern_return_t
pmap_attribute(pmap_t pmap, vm_map_offset_t va, vm_map_size_t size,
    vm_machine_attribute_t attribute, vm_machine_attribute_val_t *value)
{
	vm_map_offset_t end;
	ppnum_t pn;

	if (attribute != MATTR_CACHE)
		return KERN_INVALID_ARGUMENT;
	for (end = va + size, va = trunc_page_64(va); va < end; va += PAGE_SIZE) {
		pn = pmap_find_phys(pmap, va);
		if (pn == 0)
			continue;
		switch (*value) {
		case MATTR_VAL_CACHE_FLUSH:
		case MATTR_VAL_DCACHE_FLUSH:
		case MATTR_VAL_CACHE_SYNC:
		case MATTR_VAL_ICACHE_FLUSH:
			pmap_sync_page_attributes_phys(pn);
			break;
		default:
			return KERN_INVALID_ARGUMENT;
		}
	}
	return KERN_SUCCESS;
}

void
pmap_set_noencrypt(__unused ppnum_t pn)
{
}

void
pmap_clear_noencrypt(__unused ppnum_t pn)
{
}

boolean_t
pmap_is_noencrypt(__unused ppnum_t pn)
{
	return FALSE;
}

/* ---- physical memory access ---- */

static inline void *
pg_kva(ppnum_t pn)
{
	return (void *)phystokv(ptoa(pn));
}

void
pmap_zero_page(ppnum_t pn)
{
	bzero(pg_kva(pn), PAGE_SIZE);
}

void
pmap_zero_part_page(ppnum_t pn, vm_offset_t offset, vm_size_t len)
{
	bzero((char *)pg_kva(pn) + offset, len);
}

void
pmap_copy_page(ppnum_t src, ppnum_t dst)
{
	bcopy(pg_kva(src), pg_kva(dst), PAGE_SIZE);
}

void
pmap_copy_part_page(ppnum_t src, vm_offset_t src_offset, ppnum_t dst,
    vm_offset_t dst_offset, vm_size_t len)
{
	bcopy((char *)pg_kva(src) + src_offset, (char *)pg_kva(dst) + dst_offset, len);
}

void
pmap_copy_part_lpage(vm_offset_t src, ppnum_t dst, vm_offset_t dst_offset, vm_size_t len)
{
	bcopy((void *)src, (char *)pg_kva(dst) + dst_offset, len);
}

void
pmap_copy_part_rpage(ppnum_t src, vm_offset_t src_offset, vm_offset_t dst, vm_size_t len)
{
	bcopy((char *)pg_kva(src) + src_offset, (void *)dst, len);
}

void
fillPage(ppnum_t pn, unsigned int fill)
{
	unsigned int *p = (unsigned int *)pg_kva(pn);
	unsigned int i;

	for (i = 0; i < PAGE_SIZE / sizeof(unsigned int); i++)
		p[i] = fill;
}

static void *
phys_kva(addr64_t pa, vm_size_t len, const char *what)
{
	if (pa >> 32 || !pmap_phys_in_window((pmap_paddr_t)pa, len))
		panic("%s: %016llx (+%u) is not RAM", what, pa, (unsigned)len);
	return (void *)phystokv((pmap_paddr_t)pa);
}

void
bzero_phys(addr64_t pa, uint32_t len)
{
	bzero(phys_kva(pa, len, "bzero_phys"), len);
}

void
bzero_phys_nc(addr64_t pa, uint32_t len)
{
	bzero_phys(pa, len);
}

void
bcopy_phys(addr64_t src, addr64_t dst, vm_size_t len)
{
	bcopy(phys_kva(src, len, "bcopy_phys"), phys_kva(dst, len, "bcopy_phys"), len);
}

/*
 * Reach one physical address: RAM through the window, anything else
 * through the copy window with interrupts off. *state is for phys_done().
 */
static volatile void *
phys_begin(addr64_t pa64, uint32_t *state)
{
	pmap_paddr_t pa = (pmap_paddr_t)pa64;

	if (pmap_phys_in_window(pa, 8)) {
		*state = 0xFFFFFFFFu;
		return (volatile void *)phystokv(pa);
	}
	*state = arm_disable_interrupts();
	*cwin_pte = (pa & ARM_PTE_PAGE_MASK) | ARM_PTE_SMALL | ARM_PTE_AP_KRW |
	    ARM_PTE_MEM_DEVICE | ARM_PTE_XN;
	arm_sync_tt(cwin_pte);
	arm_tlb_flush_mva(cwin_va, 0);
	return (volatile void *)(cwin_va | (pa & PAGE_MASK));
}

static void
phys_done(uint32_t state)
{
	if (state == 0xFFFFFFFFu)
		return;
	*cwin_pte = 0;
	arm_sync_tt(cwin_pte);
	arm_tlb_flush_mva(cwin_va, 0);
	arm_restore_interrupts(state);
}

#define ML_PHYS_RW(name, type, rtype)						\
rtype ml_phys_read_##name##_64(addr64_t pa)					\
{										\
	uint32_t s;								\
	rtype v = *(volatile type *)phys_begin(pa, &s);			\
	phys_done(s);								\
	return v;								\
}										\
rtype ml_phys_read_##name(vm_offset_t pa)					\
{										\
	return ml_phys_read_##name##_64((addr64_t)pa);				\
}										\
void ml_phys_write_##name##_64(addr64_t pa, rtype data)			\
{										\
	uint32_t s;								\
	*(volatile type *)phys_begin(pa, &s) = (type)data;			\
	phys_done(s);								\
}										\
void ml_phys_write_##name(vm_offset_t pa, rtype data)				\
{										\
	ml_phys_write_##name##_64((addr64_t)pa, data);				\
}

ML_PHYS_RW(byte, uint8_t, unsigned int)
ML_PHYS_RW(half, uint16_t, unsigned int)
ML_PHYS_RW(word, uint32_t, unsigned int)
ML_PHYS_RW(double, uint64_t, unsigned long long)

unsigned int
ml_phys_read_64(addr64_t pa)
{
	return ml_phys_read_word_64(pa);
}

unsigned int
ml_phys_read(vm_offset_t pa)
{
	return ml_phys_read_word_64(pa);
}

void
ml_phys_write_64(addr64_t pa, unsigned int data)
{
	ml_phys_write_word_64(pa, data);
}

void
ml_phys_write(vm_offset_t pa, unsigned int data)
{
	ml_phys_write_word_64(pa, data);
}

/*
 * Copy with one side physical, as PowerPC defines it: cppvPsrc/cppvPsnk
 * say which side is physical; the virtual side is user space, or the
 * kernel with cppvKmap.
 */
kern_return_t
copypv(addr64_t source, addr64_t sink, unsigned int size, int which)
{
	unsigned int csize;
	void *src, *dst;

	if ((which & (cppvPsrc | cppvPsnk)) == 0)
		panic("copypv: no physical side (which = %x)", which);
	while (size > 0) {
		csize = PAGE_SIZE - (unsigned int)(source & PAGE_MASK);
		if (csize > PAGE_SIZE - (sink & PAGE_MASK))
			csize = PAGE_SIZE - (unsigned int)(sink & PAGE_MASK);
		if (csize > size)
			csize = size;
		src = (which & cppvPsrc) ? phys_kva(source, csize, "copypv") : (void *)(vm_offset_t)source;
		dst = (which & cppvPsnk) ? phys_kva(sink, csize, "copypv") : (void *)(vm_offset_t)sink;

		if ((which & (cppvPsrc | cppvPsnk)) == (cppvPsrc | cppvPsnk) || (which & cppvKmap)) {
			bcopy(src, dst, csize);
		} else if (which & cppvPsrc) {
			if (copyout(src, (user_addr_t)sink, csize))
				return KERN_FAILURE;
		} else {
			if (copyin((user_addr_t)source, dst, csize))
				return KERN_FAILURE;
		}
		if (which & cppvFsrc)
			flush_dcache64(source, csize, (which & cppvPsrc) != 0);
		if (which & cppvFsnk)
			flush_dcache64(sink, csize, (which & cppvPsnk) != 0);
		if ((which & cppvPsrc) && !(which & cppvNoRefSrc))
			pa_set_attr((pmap_paddr_t)source & ~PAGE_MASK, PA_REF);
		if ((which & cppvPsnk) && !(which & cppvNoModSnk))
			pa_set_attr((pmap_paddr_t)sink & ~PAGE_MASK, PA_REF | PA_MOD);
		source += csize;
		sink += csize;
		size -= csize;
	}
	return KERN_SUCCESS;
}

/* Copy between kernel addresses, stopping at the first unmapped page. */
vm_size_t
ml_nofault_copy(vm_offset_t virtsrc, vm_offset_t virtdst, vm_size_t size)
{
	vm_size_t done = 0, n;
	addr64_t ps, pd;

	while (done < size) {
		ps = kvtophys(virtsrc);
		pd = kvtophys(virtdst);
		if (ps == 0 || pd == 0 || !pmap_phys_in_window((pmap_paddr_t)ps, 1) ||
		    !pmap_phys_in_window((pmap_paddr_t)pd, 1))
			break;
		n = PAGE_SIZE - (virtsrc & PAGE_MASK);
		if (n > PAGE_SIZE - (virtdst & PAGE_MASK))
			n = PAGE_SIZE - (virtdst & PAGE_MASK);
		if (n > size - done)
			n = size - done;
		bcopy((void *)phystokv((pmap_paddr_t)ps), (void *)phystokv((pmap_paddr_t)pd), n);
		virtsrc += n;
		virtdst += n;
		done += n;
	}
	return done;
}

/* Give boot-time memory in the RAM window to the VM. */
void
ml_static_mfree(vm_offset_t vaddr, vm_size_t size)
{
	vm_offset_t va;
	ppnum_t pn;

	for (va = trunc_page(vaddr); va < round_page(vaddr + size); va += PAGE_SIZE) {
		if (va < gVirtBase || va - gVirtBase >= gPhysSize)
			panic("ml_static_mfree: %08x is outside the RAM window", va);
		pn = (ppnum_t)atop(va - gVirtBase + gPhysBase);
		vm_page_create(pn, pn + 1);
		vm_page_wire_count--;
	}
}
