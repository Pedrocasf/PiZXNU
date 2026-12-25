/*
 * Copyright (c) 2003-2008 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: the ARM commpage, data only. Its layout is in cpu_capabilities.h.
 */

#include <mach/mach_types.h>
#include <mach/machine.h>
#include <mach/vm_map.h>
#include <mach/mach_vm.h>
#include <arm/machine_routines.h>
#include <arm/proc_reg.h>
#include <machine/cpu_capabilities.h>
#include <machine/commpage.h>
#include <machine/pmap.h>
#include <vm/vm_kern.h>
#include <vm/vm_map.h>
#include <ipc/ipc_port.h>

extern vm_map_t	commpage32_map;		/* the submap, vm_shared_region.c */

char	*commPagePtr32;			/* kernel virtual address of the commpage */
int	_cpu_capabilities;

/* What dyld's and libSystem's __commpage_gettimeofday() read. */
struct commpage_timeofday {
	volatile uint64_t	TimeBase;	/* 0: not valid, use the system call */
	uint32_t		TimeStamp_sec;
	uint32_t		TimeStamp_usec;
	uint32_t		TimeBaseTicks_per_sec;
	uint32_t		TimeBaseTicks_per_usec;
	uint64_t		TimeBase_magic;
	uint32_t		TimeBase_add;
	uint32_t		TimeBase_shift;
};

#define COMMPAGE(type, addr) \
	((volatile type *)((uintptr_t)commPagePtr32 + ((addr) - _COMM_PAGE_BASE_ADDRESS)))

int
_get_cpu_capabilities(void)
{
	return _cpu_capabilities;
}

static void *
commpage_allocate( 
	vm_map_t	submap,			// commpage32_map or commpage_map64
	size_t		area_used )		// _COMM_PAGE32_AREA_USED or _COMM_PAGE64_AREA_USED
{
	vm_offset_t	kernel_addr = 0;	// address of commpage in kernel map
	vm_offset_t	zero = 0;
	vm_size_t	size = area_used;	// size actually populated
	vm_map_entry_t	entry;
	ipc_port_t	handle;

	if (submap == NULL)
		panic("commpage submap is null");

	if (vm_map(kernel_map,&kernel_addr,area_used,0,VM_FLAGS_ANYWHERE,NULL,0,FALSE,VM_PROT_ALL,VM_PROT_ALL,VM_INHERIT_NONE))
		panic("cannot allocate commpage");

	if (vm_map_wire(kernel_map,kernel_addr,kernel_addr+area_used,VM_PROT_DEFAULT,FALSE))
		panic("cannot wire commpage");

	/* 
	 * Now that the object is created and wired into the kernel map, mark it so that no delay
	 * copy-on-write will ever be performed on it as a result of mapping it into user-space.
	 * If such a delayed copy ever occurred, we could remove the kernel's wired mapping - and
	 * that would be a real disaster.
	 *
	 * JMM - What we really need is a way to create it like this in the first place.
	 */
	if (!vm_map_lookup_entry( kernel_map, vm_map_trunc_page(kernel_addr), &entry) || entry->is_sub_map)
		panic("cannot find commpage entry");
	entry->object.vm_object->copy_strategy = MEMORY_OBJECT_COPY_NONE;

	if (mach_make_memory_entry( kernel_map,		// target map
				    &size,		// size 
				    kernel_addr,	// offset (address in kernel map)
				    VM_PROT_ALL,	// map it RWX
				    &handle,		// this is the object handle we get
				    NULL ))		// parent_entry (what is this?)
		panic("cannot make entry for commpage");

	if (vm_map_64(	submap,				// target map (shared submap)
			&zero,				// address (map into 1st page in submap)
			area_used,			// size
			0,				// mask
			VM_FLAGS_FIXED,			// flags (it must be 1st page in submap)
			handle,				// port is the memory entry we just made
			0,                              // offset (map 1st page in memory entry)
			FALSE,                          // copy
			VM_PROT_READ|VM_PROT_EXECUTE,   // cur_protection (R-only in user map)
			VM_PROT_READ|VM_PROT_EXECUTE,   // max_protection
			VM_INHERIT_SHARE ))             // inheritance
		panic("cannot map commpage");

	ipc_port_release(handle);

	return (void*)(intptr_t)kernel_addr;                     // return address in kernel map
}

void
commpage_populate(void)
{
	commPagePtr32 = commpage_allocate(commpage32_map, _COMM_PAGE32_AREA_USED);
	bzero(commPagePtr32, _COMM_PAGE32_AREA_USED);

	/* One ARM1176: 32-byte cache lines, VFP, a user-readable TLS register. */
	_cpu_capabilities = kCache32 | kFastThreadLocalStorage | kHasVfp | kUP |
	    (1 << kNumCPUsShift);

	*COMMPAGE(uint16_t, _COMM_PAGE_VERSION) = _COMM_PAGE_THIS_VERSION;
	*COMMPAGE(uint32_t, _COMM_PAGE_CPU_CAPABILITIES) = _cpu_capabilities;
	*COMMPAGE(uint16_t, _COMM_PAGE_CACHE_LINESIZE) = 32;
	*COMMPAGE(uint32_t, _COMM_PAGE_SPIN_COUNT) = 1;
	*COMMPAGE(uint8_t, _COMM_PAGE_ACTIVE_CPUS) = 1;
	*COMMPAGE(uint8_t, _COMM_PAGE_PHYSICAL_CPUS) = 1;
	*COMMPAGE(uint8_t, _COMM_PAGE_LOGICAL_CPUS) = 1;
	*COMMPAGE(uint64_t, _COMM_PAGE_MEMORY_SIZE) = machine_info.max_mem;
}

/*
 * The time was exactly secs at abstime; (0, 0, 0) means unknown. For up to a
 * second after that, user code computes the microseconds itself:
 *
 *	usec = TimeStamp_usec + ((ticks * magic) >> 32 >> shift)
 *
 * After it, user code makes the system call, which gets here again.
 */
void
commpage_set_timestamp(uint64_t abstime, uint64_t secs, uint32_t ticks_per_sec)
{
	struct commpage_timeofday *t;

	if (commPagePtr32 == NULL)
		return;
	t = (struct commpage_timeofday *)
	    ((uintptr_t)commPagePtr32 + (_COMM_PAGE_TIMEOFDAY_DATA - _COMM_PAGE_BASE_ADDRESS));

	t->TimeBase = 0;
	arm_dsb();
	/*
	 * A tick is a microsecond. The factor 1 doesn't fit in magic; the
	 * nearest one gives ticks - 1 (0 for 0 ticks), so start at 1.
	 */
	if (ticks_per_sec != USEC_PER_SEC)
		return;
	t->TimeStamp_sec = (uint32_t)secs;
	t->TimeStamp_usec = 1;
	t->TimeBaseTicks_per_sec = ticks_per_sec;
	t->TimeBaseTicks_per_usec = 1;
	t->TimeBase_magic = 0xFFFFFFFFu;
	t->TimeBase_add = 0;
	t->TimeBase_shift = 0;
	arm_dsb();
	t->TimeBase = abstime;
}

void
commpage_set_memory_pressure(unsigned int pressure)
{
	if (commPagePtr32 != NULL)
		*COMMPAGE(uint32_t, _COMM_PAGE_MEMORY_PRESSURE) = pressure;
}

void
commpage_set_spin_count(unsigned int count)
{
	if (commPagePtr32 != NULL)
		*COMMPAGE(uint32_t, _COMM_PAGE_SPIN_COUNT) = count ? count : 1;
}
