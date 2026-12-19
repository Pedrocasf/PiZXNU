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
 * PiZXNU: self-test for atomic.c, linked only into the early kernel (the
 * top-level Makefile), which runs it at boot; `make test` checks the
 * result on QEMU. It supplies the few kernel symbols atomic.c needs.
 */

#include <stdint.h>
#include <arm/hw_lock_types.h>

uint32_t	hw_atomic_add(volatile uint32_t *, uint32_t);
uint32_t	hw_atomic_sub(volatile uint32_t *, uint32_t);
uint32_t	hw_atomic_or(volatile uint32_t *, uint32_t);
uint32_t	hw_atomic_and(volatile uint32_t *, uint32_t);
uint32_t	hw_compare_and_store(uint32_t, uint32_t, volatile uint32_t *);
unsigned char	OSCompareAndSwap64(uint64_t, uint64_t, volatile uint64_t *);
int64_t		OSAddAtomic64(int64_t, volatile int64_t *);
void		hw_lock_init(hw_lock_t);
void		hw_lock_unlock(hw_lock_t);
unsigned int	hw_lock_to(hw_lock_t, unsigned int);
unsigned int	hw_lock_try(hw_lock_t);
unsigned int	hw_lock_held(hw_lock_t);
void		setbit(int, int *);
void		clrbit(int, int *);
int		testbit(int, int *);
int		ffsbit(int *);
int		ffs(unsigned int);

int		arm_atomic_selftest(unsigned int *failed);

/* What atomic.c needs from the kernel. */
unsigned int	LockTimeOut = 1000;
static int	preemption_level;

void _disable_preemption(void) { preemption_level++; }
void _enable_preemption(void) { preemption_level--; }

void panic(const char *fmt, ...) __attribute__((noreturn));
void
panic(const char *fmt, ...)
{
	(void)fmt;
	for (;;)
		;
}

static uint32_t
cpsr(void)
{
	uint32_t v;
	__asm__ volatile("mrs %0, cpsr" : "=r"(v));
	return v;
}

/*
 * Returns the number of checks run; *failed is the number of the first
 * check that failed, or 0.
 */
int
arm_atomic_selftest(unsigned int *failed)
{
	volatile uint32_t w = 5;
	volatile uint64_t q = 0x00000001FFFFFFFFULL;
	volatile int64_t s = 0x00000000FFFFFFFFLL;
	hw_lock_data_t lock;
	int bits[3] = { 0, 0, 0 };
	uint32_t ps = cpsr();
	int n = 0;

	*failed = 0;
#define CHECK(cond)	do { n++; if (!(cond) && *failed == 0) *failed = n; } while (0)

	CHECK(hw_atomic_add(&w, 3) == 8 && w == 8);			/* 1 */
	CHECK(hw_atomic_sub(&w, 10) == 0xFFFFFFFEu);			/* 2 */
	CHECK(hw_atomic_or(&w, 1) == 0xFFFFFFFFu);			/* 3 */
	CHECK(hw_atomic_and(&w, 0xF0) == 0xF0 && w == 0xF0);		/* 4 */
	CHECK(hw_compare_and_store(0xF0, 7, &w) == 1 && w == 7);	/* 5 */
	CHECK(hw_compare_and_store(0xF0, 9, &w) == 0 && w == 7);	/* 6 */

	CHECK(OSCompareAndSwap64(0x00000001FFFFFFFFULL, 0x1234567800000000ULL, &q) &&
	    q == 0x1234567800000000ULL);				/* 7 */
	CHECK(!OSCompareAndSwap64(0, 1, &q) && q == 0x1234567800000000ULL); /* 8 */
	CHECK(OSAddAtomic64(1, &s) == 0xFFFFFFFFLL && s == 0x100000000LL); /* 9 */
	CHECK(OSAddAtomic64(-0x100000001LL, &s) == 0x100000000LL && s == -1); /* 10 */
	CHECK((cpsr() & 0xFF) == (ps & 0xFF));	/* I, F, mode as they were */ /* 11 */

	hw_lock_init(&lock);
	CHECK(!hw_lock_held(&lock));					/* 12 */
	CHECK(hw_lock_try(&lock) && hw_lock_held(&lock) &&
	    preemption_level == 1);					/* 13 */
	CHECK(!hw_lock_try(&lock) && preemption_level == 1);		/* 14 */
	CHECK(!hw_lock_to(&lock, 50) && preemption_level == 1);	/* 15 */
	hw_lock_unlock(&lock);
	CHECK(!hw_lock_held(&lock) && preemption_level == 0);		/* 16 */
	CHECK(hw_lock_to(&lock, 50) && preemption_level == 1);		/* 17 */
	hw_lock_unlock(&lock);
	CHECK(preemption_level == 0);					/* 18 */

	setbit(63, bits);
	setbit(37, bits);
	CHECK(bits[0] == 0 && bits[1] == (int)0x80000020 && testbit(37, bits) &&
	    !testbit(36, bits));					/* 19 */
	CHECK(ffsbit(bits) == 37);					/* 20 */
	setbit(2, bits);
	CHECK(ffsbit(bits) == 2);					/* 21 */
	clrbit(2, bits);
	clrbit(37, bits);
	CHECK(ffsbit(bits) == 63 && bits[0] == 0);			/* 22 */
	CHECK(ffs(0) == 0 && ffs(1) == 1 && ffs(0x18) == 4 &&
	    ffs(0x80000000u) == 32);					/* 23 */
#undef CHECK
	return n;
}
