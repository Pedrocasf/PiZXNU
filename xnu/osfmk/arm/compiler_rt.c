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
 * PiZXNU: the compiler run-time helpers ARMv6 cannot synthesize itself.
 *
 * ARM1176 has no integer divide instruction, so clang calls these for /
 * and % on 32- and 64-bit integers. The kernel is freestanding: there is
 * no libgcc or compiler-rt to link. Everything below uses shifts and
 * compares only, so none of it can recurse into itself.
 *
 * The signed wrappers take magnitudes as unsigned values, which keeps the
 * most negative value (0x80000000 / 0x80000000...) from overflowing.
 * Division by zero returns 0 instead of trapping: the kernel has no
 * defined result to hand back and no place to raise a signal.
 *
 * Also here: __cxa_atexit(). libkern's C++ objects register destructors at
 * static-construction time; the kernel never runs them, so registration
 * is accepted and ignored.
 */

#include <stdint.h>

/* ---- 32-bit ---- */

uint32_t
__udivsi3(uint32_t n, uint32_t d)
{
	uint64_t r = 0;
	uint32_t q = 0;
	int i;

	if (d == 0)
		return 0;

	for (i = 31; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1);
		if (r >= d) {
			r -= d;
			q |= (uint32_t)1 << i;
		}
	}
	return q;
}

uint32_t
__umodsi3(uint32_t n, uint32_t d)
{
	uint64_t r = 0;
	int i;

	if (d == 0)
		return 0;

	for (i = 31; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1);
		if (r >= d)
			r -= d;
	}
	return (uint32_t)r;
}

int32_t
__divsi3(int32_t a, int32_t b)
{
	uint32_t ua, ub, q;
	int neg = (a < 0) != (b < 0);

	ua = (a < 0) ? (uint32_t)-(int64_t)a : (uint32_t)a;
	ub = (b < 0) ? (uint32_t)-(int64_t)b : (uint32_t)b;
	q = __udivsi3(ua, ub);
	return neg ? -(int32_t)q : (int32_t)q;
}

int32_t
__modsi3(int32_t a, int32_t b)
{
	uint32_t ua, ub, r;

	ua = (a < 0) ? (uint32_t)-(int64_t)a : (uint32_t)a;
	ub = (b < 0) ? (uint32_t)-(int64_t)b : (uint32_t)b;
	r = __umodsi3(ua, ub);
	return (a < 0) ? -(int32_t)r : (int32_t)r;
}

/* ---- 64-bit ---- */

/*
 * For a divisor above 2^63 the quotient can only be 0 or 1, and the
 * remainder is n or n-d. That also keeps the shift in the loop below
 * from overflowing: with d <= 2^63, r < d means r<<1 fits in 64 bits.
 */
uint64_t
__udivdi3(uint64_t n, uint64_t d)
{
	uint64_t r = 0, q = 0;
	int i;

	if (d == 0)
		return 0;
	if (d > ((uint64_t)1 << 63))
		return (n >= d) ? 1 : 0;

	for (i = 63; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1);
		if (r >= d) {
			r -= d;
			q |= (uint64_t)1 << i;
		}
	}
	return q;
}

uint64_t
__umoddi3(uint64_t n, uint64_t d)
{
	uint64_t r = 0;
	int i;

	if (d == 0)
		return 0;
	if (d > ((uint64_t)1 << 63))
		return (n >= d) ? n - d : n;

	for (i = 63; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1);
		if (r >= d)
			r -= d;
	}
	return r;
}

int64_t
__divdi3(int64_t a, int64_t b)
{
	uint64_t ua, ub, q;
	int neg = (a < 0) != (b < 0);

	ua = (a < 0) ? -(uint64_t)a : (uint64_t)a;
	ub = (b < 0) ? -(uint64_t)b : (uint64_t)b;
	q = __udivdi3(ua, ub);
	return neg ? -(int64_t)q : (int64_t)q;
}

int64_t
__moddi3(int64_t a, int64_t b)
{
	uint64_t ua, ub, r;

	ua = (a < 0) ? -(uint64_t)a : (uint64_t)a;
	ub = (b < 0) ? -(uint64_t)b : (uint64_t)b;
	r = __umoddi3(ua, ub);
	return (a < 0) ? -(int64_t)r : (int64_t)r;
}

/* ---- C++ static destructors ---- */

int
__cxa_atexit(void (*func)(void *), void *arg, void *dso_handle)
{
	(void)func;
	(void)arg;
	(void)dso_handle;
	return 0;
}
