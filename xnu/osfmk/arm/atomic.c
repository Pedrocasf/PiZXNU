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
 * PiZXNU: ARMv6 atomic operations, bit arrays and hardware spin locks.
 *
 * Word-sized read-modify-write uses LDREX/STREX. 64-bit operations disable
 * interrupts instead: the ARM1176 is a single core, and plain "-arch armv6"
 * code may not use LDREXD (an ARMv6K addition). The core is uniprocessor,
 * so no barriers are needed between CPUs; the "memory" clobbers keep the
 * compiler from moving loads and stores across the operations.
 *
 * This file needs nothing from the rest of the kernel except
 * _disable_preemption(), _enable_preemption(), panic() and LockTimeOut,
 * so the early kernel can link it with its self-test (atomic_test.c).
 */

#include <stdint.h>
#include <mach/boolean.h>
#include <arm/hw_lock_types.h>

/* The prototypes, as osfmk/kern/simple_lock.h, misc_protos.h and
 * libkern/OSAtomic.h declare them. */
extern void	_disable_preemption(void);
extern void	_enable_preemption(void);
extern void	panic(const char *, ...) __attribute__((noreturn));
extern unsigned int LockTimeOut;

uint32_t	hw_atomic_add(volatile uint32_t *dest, uint32_t delt);
uint32_t	hw_atomic_sub(volatile uint32_t *dest, uint32_t delt);
uint32_t	hw_atomic_or(volatile uint32_t *dest, uint32_t mask);
uint32_t	hw_atomic_and(volatile uint32_t *dest, uint32_t mask);
void		hw_atomic_or_noret(volatile uint32_t *dest, uint32_t mask);
void		hw_atomic_and_noret(volatile uint32_t *dest, uint32_t mask);
uint32_t	hw_compare_and_store(uint32_t oldval, uint32_t newval,
		    volatile uint32_t *dest);
unsigned char	OSCompareAndSwap(uint32_t oldValue, uint32_t newValue,
		    volatile uint32_t *address);
unsigned char	OSCompareAndSwap64(uint64_t oldValue, uint64_t newValue,
		    volatile uint64_t *address);
int64_t		OSAddAtomic64(int64_t theAmount, volatile int64_t *address);

void		hw_lock_init(hw_lock_t);
void		hw_lock_lock(hw_lock_t);
void		hw_lock_unlock(hw_lock_t);
unsigned int	hw_lock_to(hw_lock_t, unsigned int);
unsigned int	hw_lock_try(hw_lock_t);
unsigned int	hw_lock_held(hw_lock_t);

void		setbit(int which, int *bitmap);
void		clrbit(int which, int *bitmap);
int		testbit(int which, int *bitmap);
int		ffsbit(int *bitmap);
int		ffs(unsigned int mask);

static inline uint32_t
ldrex(volatile uint32_t *p)
{
	uint32_t v;
	__asm__ volatile("ldrex %0, [%1]" : "=&r"(v) : "r"(p) : "memory");
	return v;
}

/* Returns 0 when the store happened. */
static inline uint32_t
strex(uint32_t v, volatile uint32_t *p)
{
	uint32_t failed;
	__asm__ volatile("strex %0, %2, [%1]" : "=&r"(failed) : "r"(p), "r"(v) : "memory");
	return failed;
}

/* Disable IRQ and FIQ; returns the old CPSR. */
static inline uint32_t
intr_off(void)
{
	uint32_t cpsr;
	__asm__ volatile("mrs %0, cpsr\n\tcpsid if" : "=r"(cpsr) :: "memory");
	return cpsr;
}

static inline void
intr_restore(uint32_t cpsr)
{
	__asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

/* The hw_atomic_* calls return the new value. */
uint32_t
hw_atomic_add(volatile uint32_t *dest, uint32_t delt)
{
	uint32_t v;
	do {
		v = ldrex(dest) + delt;
	} while (strex(v, dest));
	return v;
}

uint32_t
hw_atomic_sub(volatile uint32_t *dest, uint32_t delt)
{
	uint32_t v;
	do {
		v = ldrex(dest) - delt;
	} while (strex(v, dest));
	return v;
}

uint32_t
hw_atomic_or(volatile uint32_t *dest, uint32_t mask)
{
	uint32_t v;
	do {
		v = ldrex(dest) | mask;
	} while (strex(v, dest));
	return v;
}

uint32_t
hw_atomic_and(volatile uint32_t *dest, uint32_t mask)
{
	uint32_t v;
	do {
		v = ldrex(dest) & mask;
	} while (strex(v, dest));
	return v;
}

void
hw_atomic_or_noret(volatile uint32_t *dest, uint32_t mask)
{
	(void)hw_atomic_or(dest, mask);
}

void
hw_atomic_and_noret(volatile uint32_t *dest, uint32_t mask)
{
	(void)hw_atomic_and(dest, mask);
}

/* Returns 1 if *dest was oldval and is now newval, else 0. */
uint32_t
hw_compare_and_store(uint32_t oldval, uint32_t newval, volatile uint32_t *dest)
{
	for (;;) {
		if (ldrex(dest) != oldval) {
			__asm__ volatile("clrex" ::: "memory");
			return 0;
		}
		if (strex(newval, dest) == 0)
			return 1;
	}
}

unsigned char
OSCompareAndSwap(uint32_t oldValue, uint32_t newValue, volatile uint32_t *address)
{
	return (unsigned char)hw_compare_and_store(oldValue, newValue, address);
}

unsigned char
OSCompareAndSwap64(uint64_t oldValue, uint64_t newValue, volatile uint64_t *address)
{
	uint32_t s = intr_off();
	unsigned char ok = (*address == oldValue);
	if (ok)
		*address = newValue;
	intr_restore(s);
	return ok;
}

/* Returns the old value, as OSAddAtomic does. */
int64_t
OSAddAtomic64(int64_t theAmount, volatile int64_t *address)
{
	uint32_t s = intr_off();
	int64_t old = *address;
	*address = old + theAmount;
	intr_restore(s);
	return old;
}

/*
 * Hardware spin locks. lock_data is 0 when free, 1 when held. Holding one
 * disables preemption, as on every XNU port.
 *
 * On a single core, a spin lock found held can never be released while we
 * spin (its holder cannot run), so contention is a deadlock. hw_lock_to's
 * timeout therefore counts spin iterations, not time: it only bounds how
 * long we wait before reporting the failure. LockTimeOut is its default.
 */
static inline unsigned int
hw_lock_grab(hw_lock_t lock)
{
	return hw_compare_and_store(0, 1, (volatile uint32_t *)&lock->lock_data);
}

void
hw_lock_init(hw_lock_t lock)
{
	lock->lock_data = 0;
}

unsigned int
hw_lock_to(hw_lock_t lock, unsigned int timeout)
{
	_disable_preemption();
	for (;;) {
		if (lock->lock_data == 0 && hw_lock_grab(lock))
			return 1;
		if (timeout-- == 0)
			break;
	}
	_enable_preemption();
	return 0;
}

void
hw_lock_lock(hw_lock_t lock)
{
	if (!hw_lock_to(lock, LockTimeOut))
		panic("hw_lock_lock: lock %p held too long (deadlock on one CPU)", lock);
}

unsigned int
hw_lock_try(hw_lock_t lock)
{
	_disable_preemption();
	if (hw_lock_grab(lock))
		return 1;
	_enable_preemption();
	return 0;
}

void
hw_lock_unlock(hw_lock_t lock)
{
	__asm__ volatile("" ::: "memory");
	((volatile struct hslock *)lock)->lock_data = 0;
	_enable_preemption();
}

unsigned int
hw_lock_held(hw_lock_t lock)
{
	return ((volatile struct hslock *)lock)->lock_data != 0;
}

/*
 * Bit arrays: bit n is bit (n % 32) of word n / 32, as on i386. ffsbit()
 * returns the lowest set bit's index; the caller guarantees one is set.
 * Atomic, like i386's lock-prefixed versions.
 */
void
setbit(int which, int *bitmap)
{
	hw_atomic_or_noret((volatile uint32_t *)&bitmap[which >> 5], 1u << (which & 31));
}

void
clrbit(int which, int *bitmap)
{
	hw_atomic_and_noret((volatile uint32_t *)&bitmap[which >> 5], ~(1u << (which & 31)));
}

int
testbit(int which, int *bitmap)
{
	return (((volatile uint32_t *)bitmap)[which >> 5] >> (which & 31)) & 1;
}

int
ffsbit(int *bitmap)
{
	int base = 0;
	while (bitmap[base >> 5] == 0)
		base += 32;
	return base + ffs((unsigned int)bitmap[base >> 5]) - 1;
}

/* 1 + index of the lowest set bit, or 0 if none (ARMv5's CLZ). */
int
ffs(unsigned int mask)
{
	if (mask == 0)
		return 0;
	return 32 - __builtin_clz(mask & -mask);
}
