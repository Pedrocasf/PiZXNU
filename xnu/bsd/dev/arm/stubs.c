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
 * These copy directly for now. A bad user address will fault in the
 * kernel; the fixup (an exception table for the user load/store
 * instructions, so copyin returns EFAULT) comes with the userland work,
 * when there is actually a user address space to test against.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/user.h>
#include <mach/message.h>
#include <kern/thread.h>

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
	bcopy((const void *)(uintptr_t)user_addr, kernel_addr, nbytes);
	return 0;
}

int
copyin(const user_addr_t user_addr, void *kernel_addr, size_t nbytes)
{
	bcopy((const void *)(uintptr_t)user_addr, kernel_addr, nbytes);
	return 0;
}

int
copyinstr(const user_addr_t user_addr, void *kernel_addr, size_t nbytes,
    size_t *lencopied)
{
	const char *from = (const char *)(uintptr_t)user_addr;
	size_t l;

	*lencopied = 0;
	for (l = 0; l < nbytes; l++) {
		((char *)kernel_addr)[l] = from[l];
		if (from[l] == '\0') {
			*lencopied = l + 1;
			return 0;
		}
	}
	*lencopied = nbytes;
	return ENAMETOOLONG;
}

int
copyoutmsg(const char *kernel_addr, user_addr_t user_addr,
    mach_msg_size_t nbytes)
{
	bcopy(kernel_addr, (void *)(uintptr_t)user_addr, nbytes);
	return 0;
}

int
copyout(const void *kernel_addr, user_addr_t user_addr, size_t nbytes)
{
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
