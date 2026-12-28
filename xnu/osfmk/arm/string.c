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
 * Copies go by words where source and destination allow it, and only
 * with aligned words, since these also run on device memory and before the
 * MMU is on.
 */

#include <stdint.h>

typedef uint32_t __attribute__((may_alias)) word_t;

void *
memcpy(void *dst, const void *src, unsigned long n)
{
	unsigned char *d = (unsigned char *)dst;
	const unsigned char *s = (const unsigned char *)src;

	if (n >= 16 && (((uintptr_t)d ^ (uintptr_t)s) & 3) == 0) {
		for (; (uintptr_t)d & 3; n--)
			*d++ = *s++;
		/*
		 * Whole cache lines: eight words at once, and the line after
		 * next already on its way.
		 */
		if (n >= 96) {
			for (; (uintptr_t)d & 31; n -= 4, d += 4, s += 4)
				*(word_t *)d = *(const word_t *)s;
			__asm__ volatile(
			    "1:	pld	[%1, #64]\n"
			    "	ldmia	%1!, {r3-r6, r8-r10, ip}\n"
			    "	sub	%2, %2, #32\n"
			    "	stmia	%0!, {r3-r6, r8-r10, ip}\n"
			    "	cmp	%2, #32\n"
			    "	bhs	1b\n"
			    : "+r"(d), "+r"(s), "+r"(n) : :
			    "r3", "r4", "r5", "r6", "r8", "r9", "r10", "ip",
			    "cc", "memory");
		}
		for (; n >= 16; n -= 16, d += 16, s += 16) {
			uint32_t a = ((const word_t *)s)[0];
			uint32_t b = ((const word_t *)s)[1];
			uint32_t c = ((const word_t *)s)[2];
			uint32_t e = ((const word_t *)s)[3];

			((word_t *)d)[0] = a;
			((word_t *)d)[1] = b;
			((word_t *)d)[2] = c;
			((word_t *)d)[3] = e;
		}
		for (; n >= 4; n -= 4, d += 4, s += 4)
			*(word_t *)d = *(const word_t *)s;
	}
	while (n--)
		*d++ = *s++;
	return dst;
}
void *
memmove(void *dst, const void *src, unsigned long n)
{
	unsigned char *d = (unsigned char *)dst;
	const unsigned char *s = (const unsigned char *)src;

	/* memcpy() goes upwards, so it can also move data down. */
	if (d <= s || d >= s + n)
		return memcpy(dst, src, n);

	d += n;
	s += n;
	if (n >= 16 && (((uintptr_t)d ^ (uintptr_t)s) & 3) == 0) {
		for (; (uintptr_t)d & 3; n--)
			*--d = *--s;
		for (; n >= 4; n -= 4) {
			d -= 4;
			s -= 4;
			*(word_t *)d = *(const word_t *)s;
		}
	}
	while (n--)
		*--d = *--s;
	return dst;
}
void *
memset(void *dst, int c, unsigned long n)
{
	unsigned char *d = (unsigned char *)dst;
	unsigned char v = (unsigned char)c;

	if (n >= 16) {
		uint32_t w = v * 0x01010101u;

		for (; (uintptr_t)d & 3; n--)
			*d++ = v;
		if (n >= 96) {
			for (; (uintptr_t)d & 31; n -= 4, d += 4)
				*(word_t *)d = w;
			__asm__ volatile(
			    "	mov	r3, %2\n"
			    "	mov	r4, %2\n"
			    "	mov	r5, %2\n"
			    "	mov	r6, %2\n"
			    "1:	sub	%1, %1, #32\n"
			    "	stmia	%0!, {r3-r6}\n"
			    "	cmp	%1, #32\n"
			    "	stmia	%0!, {r3-r6}\n"
			    "	bhs	1b\n"
			    : "+r"(d), "+r"(n) : "r"(w) :
			    "r3", "r4", "r5", "r6", "cc", "memory");
		}
		for (; n >= 16; n -= 16, d += 16) {
			((word_t *)d)[0] = w;
			((word_t *)d)[1] = w;
			((word_t *)d)[2] = w;
			((word_t *)d)[3] = w;
		}
	}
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
	/* Unlike memcpy(), bcopy() has to handle areas that overlap. */
	memmove(dst, src, n);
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
