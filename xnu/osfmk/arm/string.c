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
 * PiZXNU: the C string and memory routines the kernel links against
 * (osfmk/i386/bcopy.s and loose_ends.c on Intel, osfmk/ppc/bcopy.s on
 * PowerPC).
 *
 * ARMv6 faults on unaligned LDM/STRD, and ldrd is not available to the
 * compiler with -mno-thumb anyway, so these work a byte at a time. That
 * is plenty at bring-up: none of them is on a hot path yet. Word-at-a-
 * time versions can go in osfmk/arm/string.s once there is a reason.
 */

#include <stdint.h>

void *
memcpy(void *dst, const void *src, unsigned long n)
{
	unsigned char *d = (unsigned char *)dst;
	const unsigned char *s = (const unsigned char *)src;

	while (n--)
		*d++ = *s++;
	return dst;
}

void *
memmove(void *dst, const void *src, unsigned long n)
{
	unsigned char *d = (unsigned char *)dst;
	const unsigned char *s = (const unsigned char *)src;

	if (d == s || n == 0)
		return dst;
	if (d < s || d >= s + n) {
		while (n--)
			*d++ = *s++;
	} else {
		d += n;
		s += n;
		while (n--)
			*--d = *--s;
	}
	return dst;
}

void *
memset(void *dst, int c, unsigned long n)
{
	unsigned char *d = (unsigned char *)dst;
	unsigned char v = (unsigned char)c;

	while (n--)
		*d++ = v;
	return dst;
}

int
memcmp(const void *a, const void *b, unsigned long n)
{
	const unsigned char *p = (const unsigned char *)a;
	const unsigned char *q = (const unsigned char *)b;

	while (n--) {
		if (*p != *q)
			return (int)*p - (int)*q;
		p++;
		q++;
	}
	return 0;
}

/* bcmp: 0 if equal, nonzero otherwise. */
int
bcmp(const void *a, const void *b, unsigned long n)
{
	return memcmp(a, b, n);
}

/* bcopy: source first, destination second. */
void
bcopy(const void *src, void *dst, unsigned long n)
{
	memcpy(dst, src, n);
}

void
ovbcopy(const void *src, void *dst, unsigned long n)
{
	memmove(dst, src, n);
}

void
bzero(void *dst, unsigned long n)
{
	memset(dst, 0, n);
}

unsigned long
strlen(const char *s)
{
	const char *p = s;

	while (*p)
		p++;
	return (unsigned long)(p - s);
}

/*
 * External forms of the byte swaps. <libkern/machine/OSByteOrder.h> makes
 * these static inline for most users, but a few translation units see the
 * __DARWIN_OSSwapInt16/32 macros without that header and call them.
 */
uint16_t
_OSSwapInt16(uint16_t data)
{
	return (uint16_t)((data << 8) | (data >> 8));
}

uint32_t
_OSSwapInt32(uint32_t data)
{
	return __builtin_bswap32(data);
}
