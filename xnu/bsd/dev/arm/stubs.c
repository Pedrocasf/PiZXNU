/*
 * Copyright (c) 2000 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: copyin/copyout and the other small BSD machine-dependent
 * routines that live in bsd/dev/<arch>/stubs.c on Intel and PowerPC.
 *
 * The current thread's user pmap is active in TTBR0 while it runs kernel
 * code, so a user address can be accessed directly once its page has been
 * faulted in.  We fault each page through the VM (which also checks the
 * mapping's protection), open the emulated reference/modify bits with
 * arm_fast_fault(), and then copy.  A fault in the copy itself would still
 * be a kernel abort; that can only happen if another thread unmaps the page
 * in the tiny window between the fault and the copy.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/user.h>
#include <mach/message.h>
#include <kern/thread.h>
#include <mach/boolean.h>
#include <mach/kern_return.h>
#include <mach/vm_param.h>
#include <mach/vm_prot.h>
#include <mach/vm_types.h>
#include <vm/vm_map.h>
#include <vm/vm_protos.h>
#include <vm/vm_kern.h>
#include <vm/vm_fault.h>

/* From the ARM pmap (osfmk/arm/pmap.c); that header is kernel-private. */
extern kern_return_t arm_fast_fault(pmap_t, vm_map_offset_t, vm_prot_t,
    boolean_t);

extern void *get_bsduthreadarg(thread_t);
extern int *get_bsduthreadrval(thread_t);
extern int copyin(const user_addr_t, void *, size_t);
extern int copyinstr(const user_addr_t, void *, size_t, size_t *);
extern int copyout(const void *, user_addr_t, size_t);
extern int copyinmsg(const user_addr_t, char *, mach_msg_size_t);
extern int copyoutmsg(const char *, user_addr_t, mach_msg_size_t);
extern int copyoutstr(const void *, user_addr_t, size_t, size_t *);
extern int copystr(const void *, void *, size_t, size_t *);
extern int copywithin(void *, void *, size_t);

/*
 * Make one user page resident and accessible with the requested protection.
 * vm_fault() checks the VM map's protection even when the page is already
 * resident; arm_fast_fault() then opens the ARMv6 reference/modify emulation.
 */
static int
user_page_fault(vm_map_t map, pmap_t pmap, vm_map_offset_t page,
    vm_prot_t prot)
{
	if (vm_fault(map, page, prot, FALSE, THREAD_UNINT, NULL, 0) !=
	    KERN_SUCCESS)
		return EFAULT;
	(void)arm_fast_fault(pmap, page, prot, TRUE);
	return 0;
}

static int
user_range_ok(vm_map_t map, user_addr_t user_addr, size_t nbytes)
{
	vm_map_offset_t min = get_map_min(map);
	vm_map_offset_t max = get_map_max(map);

	return user_addr >= min && user_addr <= max &&
	    nbytes <= max - user_addr;
}

static int
user_fault_range(vm_map_t map, pmap_t pmap, user_addr_t user_addr,
    size_t nbytes, vm_prot_t prot)
{
	user_addr_t va;
	size_t left;

	va = user_addr;
	left = nbytes;
	while (left > 0) {
		vm_map_offset_t page = (vm_map_offset_t)trunc_page_64(va);
		size_t chunk = PAGE_SIZE - (size_t)(va & PAGE_MASK);
		int error;

		error = user_page_fault(map, pmap, page, prot);
		if (error)
			return error;
		if (chunk > left)
			chunk = left;
		va += chunk;
		left -= chunk;
	}
	return 0;
}

int
copyoutstr(const void *from, user_addr_t to, size_t maxlen, size_t *lencopied)
{
	size_t slen, len;
	int error = 0;

	slen = strlen((const char *)from) + 1;
	if (slen > maxlen)
		error = ENAMETOOLONG;
	len = (maxlen < slen) ? maxlen : slen;
	if (copyout(from, to, len))
		error = EFAULT;
	*lencopied = len;
	return error;
}

int
copystr(const void *vfrom, void *vto, size_t maxlen, size_t *lencopied)
{
	const char *from = (const char *)vfrom;
	char *to = (char *)vto;
	size_t l;

	for (l = 0; l < maxlen; l++) {
		if ((*to++ = *from++) == '\0') {
			if (lencopied)
				*lencopied = l + 1;
			return 0;
		}
	}
	if (lencopied)
		*lencopied = maxlen;
	return ENAMETOOLONG;
}

int
copywithin(void *src, void *dst, size_t count)
{
	bcopy(src, dst, count);
	return 0;
}

int
copyinmsg(const user_addr_t user_addr, char *kernel_addr,
    mach_msg_size_t nbytes)
{
	return copyin(user_addr, kernel_addr, nbytes);
}

int
copyin(const user_addr_t user_addr, void *kernel_addr, size_t nbytes)
{
	vm_map_t map;
	pmap_t pmap;

	if (nbytes == 0)
		return 0;
	map = current_map();
	if (map == VM_MAP_NULL)
		return EFAULT;
	/* A kernel thread's "user" addresses are kernel addresses (as on x86). */
	if (map == kernel_map) {
		bcopy((const void *)(uintptr_t)user_addr, kernel_addr, nbytes);
		return 0;
	}
	if (!user_range_ok(map, user_addr, nbytes))
		return EFAULT;
	pmap = get_map_pmap(map);
	if (user_fault_range(map, pmap, user_addr, nbytes, VM_PROT_READ))
		return EFAULT;
	bcopy((const void *)(uintptr_t)user_addr, kernel_addr, nbytes);
	return 0;
}

int
copyinstr(const user_addr_t user_addr, void *kernel_addr, size_t nbytes,
    size_t *lencopied)
{
	vm_map_t map;
	pmap_t pmap;
	user_addr_t va;
	size_t done = 0;
	char *dst = kernel_addr;

	if (lencopied)
		*lencopied = 0;
	if (nbytes == 0)
		return ENAMETOOLONG;

	map = current_map();
	if (map == VM_MAP_NULL)
		return EFAULT;

	if (map == kernel_map) {
		const char *from = (const char *)(uintptr_t)user_addr;
		size_t l;

		for (l = 0; l < nbytes; l++) {
			dst[l] = from[l];
			if (from[l] == '\0') {
				if (lencopied)
					*lencopied = l + 1;
				return 0;
			}
		}
		if (lencopied)
			*lencopied = nbytes;
		return ENAMETOOLONG;
	}

	if (!user_range_ok(map, user_addr, nbytes))
		return EFAULT;
	pmap = get_map_pmap(map);
	while (done < nbytes) {
		vm_map_offset_t page;
		size_t page_off, chunk, i;
		const char *src;
		int error;

		va = user_addr + done;
		page = (vm_map_offset_t)trunc_page_64(va);
		error = user_page_fault(map, pmap, page, VM_PROT_READ);
		if (error)
			return error;
		page_off = (size_t)(va & PAGE_MASK);
		chunk = PAGE_SIZE - page_off;
		if (chunk > nbytes - done)
			chunk = nbytes - done;
		src = (const char *)(uintptr_t)va;
		for (i = 0; i < chunk; i++) {
			dst[done + i] = src[i];
			if (src[i] == '\0') {
				if (lencopied)
					*lencopied = done + i + 1;
				return 0;
			}
		}
		done += chunk;
	}
	if (lencopied)
		*lencopied = nbytes;
	return ENAMETOOLONG;
}

int
copyoutmsg(const char *kernel_addr, user_addr_t user_addr,
    mach_msg_size_t nbytes)
{
	return copyout(kernel_addr, user_addr, nbytes);
}

int
copyout(const void *kernel_addr, user_addr_t user_addr, size_t nbytes)
{
	vm_map_t map;
	pmap_t pmap;

	if (nbytes == 0)
		return 0;
	map = current_map();
	if (map == VM_MAP_NULL)
		return EFAULT;
	if (map == kernel_map) {
		bcopy(kernel_addr, (void *)(uintptr_t)user_addr, nbytes);
		return 0;
	}
	if (!user_range_ok(map, user_addr, nbytes))
		return EFAULT;
	pmap = get_map_pmap(map);
	if (user_fault_range(map, pmap, user_addr, nbytes, VM_PROT_WRITE))
		return EFAULT;
	bcopy(kernel_addr, (void *)(uintptr_t)user_addr, nbytes);
	return 0;
}

void *
get_bsduthreadarg(thread_t th)
{
	struct uthread *ut = (struct uthread *)get_bsdthread_info(th);

	return (ut != NULL) ? (void *)ut->uu_arg : NULL;
}

int *
get_bsduthreadrval(thread_t th)
{
	struct uthread *ut = (struct uthread *)get_bsdthread_info(th);

	return (ut != NULL) ? &ut->uu_rval[0] : NULL;
}
