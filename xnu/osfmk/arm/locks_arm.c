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
 * PiZXNU: ARM locks for the single-core ARM1176.
 *
 *	preemption	a per-thread count, as on PowerPC (machine.preemption_count)
 *	usimple_lock	hw_lock (atomic.c) on lck_spin_t's interlock word
 *	lck_spin	the same
 *	lck_mtx		PowerPC's layout: lck_mtx_data = owner | WAIT | ILK,
 *			with the waiting and priority promotion done by the
 *			machine-independent lck_mtx_lock_wait() and friends
 *	lck_rw, lock_t	the classic Mach algorithm, all under the interlock
 *			bit. Spinning first, as i386 does, would be wasted on
 *			one core: the holder cannot run while we spin.
 *
 * current_thread() must be valid before the first lock is taken: machine
 * start-up sets TPIDRPRW before calling into machine-independent code.
 *
 * LCK_ATTR_DEBUG (indirect, "ext" locks with statistics) is not
 * implemented: every lock is direct.
 */

#include <mach_ldebug.h>

#include <kern/kalloc.h>
#include <kern/lock.h>
#include <kern/locks.h>
#include <kern/misc_protos.h>
#include <kern/thread.h>
#include <kern/processor.h>
#include <kern/sched_prim.h>
#include <kern/debug.h>
#include <kern/ast.h>
#include <string.h>

#include <arm/locks.h>
#include <arm/cpu_data.h>

unsigned int	LcksOpts = 0;

/*
 * Spin iterations hw_lock_to() tries before giving up (see atomic.c); on
 * one core this only delays the deadlock report.
 */
unsigned int	LockTimeOut = 10000000;

/* ---- preemption ---- */

static inline boolean_t
arm_interrupts_enabled(void)
{
	uint32_t cpsr;
	__asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));
	return (cpsr & 0x80) == 0;	/* CPSR.I clear */
}

void
_disable_preemption(void)
{
	current_thread()->machine.preemption_count++;
	__asm__ volatile("" ::: "memory");
}

int
get_preemption_level(void)
{
	return (int)current_thread()->machine.preemption_count;
}

static inline void
enable_preemption_common(boolean_t check)
{
	thread_t self = current_thread();

	__asm__ volatile("" ::: "memory");
	if (self->machine.preemption_count == 0)
		panic("_enable_preemption: preemption level 0 (thread %p)", self);
	if (--self->machine.preemption_count != 0 || !check)
		return;

	/*
	 * Back at level 0: take an urgent AST now, as PowerPC's
	 * DoPreemptCall does. Only with interrupts on, and checked with
	 * them off, so an interrupt can't post one in between.
	 */
	if (!arm_interrupts_enabled())
		return;
	__asm__ volatile("cpsid i" ::: "memory");
	if (*ast_pending() & AST_URGENT)
		ast_taken(AST_PREEMPTION, FALSE);
	__asm__ volatile("cpsie i" ::: "memory");
}

void
_enable_preemption(void)
{
	enable_preemption_common(TRUE);
}

void
_enable_preemption_no_check(void)
{
	enable_preemption_common(FALSE);
}

/* ---- simple locks and spin locks ---- */

void
usimple_lock_init(usimple_lock_t l, __unused unsigned short tag)
{
	hw_lock_init((hw_lock_t)&l->interlock);
}

void
usimple_lock(usimple_lock_t l)
{
	if (!hw_lock_to((hw_lock_t)&l->interlock, LockTimeOut))
		panic("simple lock deadlock detection: lock %p, value %x, thread %p",
		    l, l->interlock, current_thread());
}

void
usimple_unlock(usimple_lock_t l)
{
	hw_lock_unlock((hw_lock_t)&l->interlock);
}

unsigned int
usimple_lock_try(usimple_lock_t l)
{
	return hw_lock_try((hw_lock_t)&l->interlock);
}

lck_spin_t *
lck_spin_alloc_init(lck_grp_t *grp, lck_attr_t *attr)
{
	lck_spin_t *lck;

	if ((lck = (lck_spin_t *)kalloc(sizeof(lck_spin_t))) != 0)
		lck_spin_init(lck, grp, attr);
	return lck;
}

void
lck_spin_free(lck_spin_t *lck, lck_grp_t *grp)
{
	lck_spin_destroy(lck, grp);
	kfree(lck, sizeof(lck_spin_t));
}

void
lck_spin_init(lck_spin_t *lck, lck_grp_t *grp, __unused lck_attr_t *attr)
{
	lck->interlock = 0;
	lck_grp_reference(grp);
	lck_grp_lckcnt_incr(grp, LCK_TYPE_SPIN);
}

void
lck_spin_destroy(lck_spin_t *lck, lck_grp_t *grp)
{
	if (lck->interlock == LCK_SPIN_TAG_DESTROYED)
		return;
	lck->interlock = LCK_SPIN_TAG_DESTROYED;
	lck_grp_lckcnt_decr(grp, LCK_TYPE_SPIN);
	lck_grp_deallocate(grp);
}

void
lck_spin_lock(lck_spin_t *lck)
{
	usimple_lock((usimple_lock_t)lck);
}

void
lck_spin_unlock(lck_spin_t *lck)
{
	usimple_unlock((usimple_lock_t)lck);
}

boolean_t
lck_spin_try_lock(lck_spin_t *lck)
{
	return usimple_lock_try((usimple_lock_t)lck) ? TRUE : FALSE;
}

/* ---- mutexes ---- */

#define MTX_ILK		0x1u	/* interlock held */
#define MTX_WAIT	0x2u	/* someone may be waiting */
#define MTX_OWNER(v)	((thread_t)((v) & ~(MTX_ILK | MTX_WAIT)))

#define MTX_DATA(m)	((volatile uint32_t *)&(m)->lck_mtx_data)

/*
 * Take the interlock bit with preemption disabled; returns lck_mtx_data
 * as it was (without the bit).
 */
static uint32_t
lck_mtx_ilk_lock(lck_mtx_t *mutex)
{
	unsigned int spins = LockTimeOut;
	uint32_t v;

	_disable_preemption();
	for (;;) {
		v = *MTX_DATA(mutex);
		if (!(v & MTX_ILK) && hw_compare_and_store(v, v | MTX_ILK, MTX_DATA(mutex)))
			return v;
		if (spins-- == 0)
			panic("lck_mtx_ilk_lock: mutex %p interlock held (%x)", mutex, v);
	}
}

/* Store a new lck_mtx_data (which drops the interlock) and re-enable
 * preemption. Safe as a plain store: while the bit is set, every atomic
 * update of the word fails. */
static void
lck_mtx_ilk_release(lck_mtx_t *mutex, uint32_t data)
{
	__asm__ volatile("" ::: "memory");
	*MTX_DATA(mutex) = data & ~MTX_ILK;
	_enable_preemption();
}

/* Called by lck_mtx_lock_wait() to drop the interlock before blocking. */
boolean_t
lck_mtx_ilk_unlock(lck_mtx_t *mutex)
{
	lck_mtx_ilk_release(mutex, *MTX_DATA(mutex));
	return TRUE;
}

/* With the interlock held and the mutex free: make self the owner. */
static void
lck_mtx_take(lck_mtx_t *lck, thread_t self)
{
	int waiters = lck_mtx_lock_acquire(lck);

	lck_mtx_ilk_release(lck, (uint32_t)self | (waiters ? MTX_WAIT : 0));
}

void
lck_mtx_lock(lck_mtx_t *lck)
{
	thread_t self = current_thread();
	uint32_t v;

	if (hw_compare_and_store(0, (uint32_t)self, MTX_DATA(lck)))
		return;

	for (;;) {
		v = lck_mtx_ilk_lock(lck);
		if (MTX_OWNER(v) == THREAD_NULL) {
			lck_mtx_take(lck, self);
			return;
		}
		if (MTX_OWNER(v) == self)
			panic("lck_mtx_lock: mutex %p already owned by thread %p caller %p",
			    lck, self, __builtin_return_address(0));
		*MTX_DATA(lck) = v | MTX_WAIT | MTX_ILK;
		/* Drops the interlock, blocks; then try again. */
		lck_mtx_lock_wait(lck, MTX_OWNER(v));
	}
}

boolean_t
lck_mtx_try_lock(lck_mtx_t *lck)
{
	thread_t self = current_thread();
	uint32_t v;

	if (hw_compare_and_store(0, (uint32_t)self, MTX_DATA(lck)))
		return TRUE;

	v = lck_mtx_ilk_lock(lck);
	if (MTX_OWNER(v) == THREAD_NULL) {
		lck_mtx_take(lck, self);
		return TRUE;
	}
	lck_mtx_ilk_release(lck, v);
	return FALSE;
}

void
lck_mtx_unlock(lck_mtx_t *lck)
{
	thread_t self = current_thread();
	uint32_t v;

	if (hw_compare_and_store((uint32_t)self, 0, MTX_DATA(lck)))
		return;

	v = lck_mtx_ilk_lock(lck);
	if (MTX_OWNER(v) != self && !(LcksOpts & disLkThread))
		panic("lck_mtx_unlock: mutex %p owned by %p, not thread %p",
		    lck, MTX_OWNER(v), self);
	if (v & MTX_WAIT)
		lck_mtx_unlock_wakeup(lck, MTX_OWNER(v));
	lck_mtx_ilk_release(lck, 0);
}

void
lck_mtx_assert(lck_mtx_t *lck, unsigned int type)
{
	thread_t owner = MTX_OWNER(*MTX_DATA(lck));

	if (type == LCK_MTX_ASSERT_OWNED && owner != current_thread())
		panic("mutex (%p) not owned", lck);
	if (type == LCK_MTX_ASSERT_NOTOWNED && owner == current_thread())
		panic("mutex (%p) owned", lck);
}

lck_mtx_t *
lck_mtx_alloc_init(lck_grp_t *grp, lck_attr_t *attr)
{
	lck_mtx_t *lck;

	if ((lck = (lck_mtx_t *)kalloc(sizeof(lck_mtx_t))) != 0)
		lck_mtx_init(lck, grp, attr);
	return lck;
}

void
lck_mtx_free(lck_mtx_t *lck, lck_grp_t *grp)
{
	lck_mtx_destroy(lck, grp);
	kfree(lck, sizeof(lck_mtx_t));
}

void
lck_mtx_init(lck_mtx_t *lck, lck_grp_t *grp, __unused lck_attr_t *attr)
{
	lck->lck_mtx_data = 0;
	lck->lck_mtx_waiters = 0;
	lck->lck_mtx_pri = 0;
	lck_grp_reference(grp);
	lck_grp_lckcnt_incr(grp, LCK_TYPE_MTX);
}

void
lck_mtx_init_ext(lck_mtx_t *lck, __unused lck_mtx_ext_t *lck_ext,
    lck_grp_t *grp, lck_attr_t *attr)
{
	lck_mtx_init(lck, grp, attr);
}

void
lck_mtx_destroy(lck_mtx_t *lck, lck_grp_t *grp)
{
	if (lck->lck_mtx_tag == LCK_MTX_TAG_DESTROYED)
		return;
	lck->lck_mtx_tag = LCK_MTX_TAG_DESTROYED;
	lck_grp_lckcnt_decr(grp, LCK_TYPE_MTX);
	lck_grp_deallocate(grp);
}

/* ---- read/write locks ---- */

/*
 * The first word's bit fields, little-endian (osfmk/arm/locks.h): the
 * shared count in bits 0-15, priv_excl 16, want_excl 28, want_upgrade 29,
 * waiting 30, interlock 31.
 */
#define RW_ILK		0x80000000u
#define RW_WORD(l)	((volatile uint32_t *)&(l)->lck_rw_sw.lck_rwd)

/* One event for everyone waiting on the lock: its second word. */
#define RW_EVENT(l)	((event_t)(((unsigned int *)(l)) + 1))

static void
lck_rw_ilk_lock(lck_rw_t *lck)
{
	unsigned int spins = LockTimeOut;
	uint32_t v;

	_disable_preemption();
	for (;;) {
		v = *RW_WORD(lck);
		if (!(v & RW_ILK) && hw_compare_and_store(v, v | RW_ILK, RW_WORD(lck)))
			return;
		if (spins-- == 0)
			panic("lck_rw_ilk_lock: rw lock %p interlock held (%x)", lck, v);
	}
}

static void
lck_rw_ilk_unlock(lck_rw_t *lck)
{
	__asm__ volatile("" ::: "memory");
	lck->lck_rw_interlock = 0;
	_enable_preemption();
}

/* With the interlock held: sleep until woken, then retake it. */
static void
lck_rw_sleep_ilk(lck_rw_t *lck)
{
	wait_result_t res;

	lck->lck_rw_waiting = 1;
	res = assert_wait(RW_EVENT(lck), THREAD_UNINT);
	lck_rw_ilk_unlock(lck);
	if (res == THREAD_WAITING)
		(void)thread_block(THREAD_CONTINUE_NULL);
	lck_rw_ilk_lock(lck);
}

/* With the interlock held: note whether sleepers should be woken. */
static boolean_t
lck_rw_take_waiters(lck_rw_t *lck)
{
	if (lck->lck_rw_waiting) {
		lck->lck_rw_waiting = 0;
		return TRUE;
	}
	return FALSE;
}

void
lck_rw_lock_exclusive(lck_rw_t *lck)
{
	lck_rw_ilk_lock(lck);
	while (lck->lck_rw_want_excl)
		lck_rw_sleep_ilk(lck);
	lck->lck_rw_want_excl = 1;
	while (lck->lck_rw_shared_cnt != 0 || lck->lck_rw_want_upgrade)
		lck_rw_sleep_ilk(lck);
	lck_rw_ilk_unlock(lck);
}

void
lck_rw_lock_shared(lck_rw_t *lck)
{
	lck_rw_ilk_lock(lck);
	/* Readers join existing readers unless writers have priority. */
	while ((lck->lck_rw_want_excl || lck->lck_rw_want_upgrade) &&
	    (lck->lck_rw_shared_cnt == 0 || lck->lck_rw_priv_excl))
		lck_rw_sleep_ilk(lck);
	lck->lck_rw_shared_cnt++;
	lck_rw_ilk_unlock(lck);
}

/*
 * Returns TRUE holding the lock exclusively, or FALSE holding nothing
 * (another reader was already upgrading).
 */
boolean_t
lck_rw_lock_shared_to_exclusive(lck_rw_t *lck)
{
	boolean_t wake;

	lck_rw_ilk_lock(lck);
	if (lck->lck_rw_shared_cnt == 0)
		panic("lck_rw_lock_shared_to_exclusive: rw lock %p not held shared", lck);
	lck->lck_rw_shared_cnt--;
	if (lck->lck_rw_want_upgrade) {
		wake = (lck->lck_rw_shared_cnt == 0) && lck_rw_take_waiters(lck);
		lck_rw_ilk_unlock(lck);
		if (wake)
			thread_wakeup(RW_EVENT(lck));
		return FALSE;
	}
	lck->lck_rw_want_upgrade = 1;
	while (lck->lck_rw_shared_cnt != 0)
		lck_rw_sleep_ilk(lck);
	lck_rw_ilk_unlock(lck);
	return TRUE;
}

void
lck_rw_lock_exclusive_to_shared(lck_rw_t *lck)
{
	boolean_t wake;

	lck_rw_ilk_lock(lck);
	lck->lck_rw_shared_cnt++;
	if (lck->lck_rw_want_upgrade)
		lck->lck_rw_want_upgrade = 0;
	else if (lck->lck_rw_want_excl)
		lck->lck_rw_want_excl = 0;
	else
		panic("lck_rw_lock_exclusive_to_shared: rw lock %p not held exclusive", lck);
	wake = lck_rw_take_waiters(lck);
	lck_rw_ilk_unlock(lck);
	if (wake)
		thread_wakeup(RW_EVENT(lck));
}

lck_rw_type_t
lck_rw_done(lck_rw_t *lck)
{
	lck_rw_type_t type;
	boolean_t wake = FALSE;

	lck_rw_ilk_lock(lck);
	if (lck->lck_rw_shared_cnt != 0) {
		type = LCK_RW_TYPE_SHARED;
		lck->lck_rw_shared_cnt--;
	} else {
		type = LCK_RW_TYPE_EXCLUSIVE;
		if (lck->lck_rw_want_upgrade)
			lck->lck_rw_want_upgrade = 0;
		else if (lck->lck_rw_want_excl)
			lck->lck_rw_want_excl = 0;
		else
			panic("lck_rw_done: rw lock %p not held", lck);
	}
	if (lck->lck_rw_shared_cnt == 0)
		wake = lck_rw_take_waiters(lck);
	lck_rw_ilk_unlock(lck);
	if (wake)
		thread_wakeup(RW_EVENT(lck));
	return type;
}

boolean_t
lck_rw_try_lock_exclusive(lck_rw_t *lck)
{
	boolean_t ok = FALSE;

	lck_rw_ilk_lock(lck);
	if (!lck->lck_rw_want_excl && !lck->lck_rw_want_upgrade &&
	    lck->lck_rw_shared_cnt == 0) {
		lck->lck_rw_want_excl = 1;
		ok = TRUE;
	}
	lck_rw_ilk_unlock(lck);
	return ok;
}

boolean_t
lck_rw_try_lock_shared(lck_rw_t *lck)
{
	boolean_t ok = FALSE;

	lck_rw_ilk_lock(lck);
	if (!lck->lck_rw_want_excl && !lck->lck_rw_want_upgrade) {
		lck->lck_rw_shared_cnt++;
		ok = TRUE;
	}
	lck_rw_ilk_unlock(lck);
	return ok;
}

void
lck_rw_lock(lck_rw_t *lck, lck_rw_type_t type)
{
	if (type == LCK_RW_TYPE_SHARED)
		lck_rw_lock_shared(lck);
	else if (type == LCK_RW_TYPE_EXCLUSIVE)
		lck_rw_lock_exclusive(lck);
	else
		panic("lck_rw_lock(): Invalid RW lock type: %x", type);
}

void
lck_rw_unlock_shared(lck_rw_t *lck)
{
	lck_rw_type_t ret = lck_rw_done(lck);

	if (ret != LCK_RW_TYPE_SHARED)
		panic("lck_rw_unlock_shared(): lock %p held in mode: %d", lck, ret);
}

void
lck_rw_unlock_exclusive(lck_rw_t *lck)
{
	lck_rw_type_t ret = lck_rw_done(lck);

	if (ret != LCK_RW_TYPE_EXCLUSIVE)
		panic("lck_rw_unlock_exclusive(): lock %p held in mode: %d", lck, ret);
}

void
lck_rw_unlock(lck_rw_t *lck, lck_rw_type_t type)
{
	if (type == LCK_RW_TYPE_SHARED)
		lck_rw_unlock_shared(lck);
	else if (type == LCK_RW_TYPE_EXCLUSIVE)
		lck_rw_unlock_exclusive(lck);
	else
		panic("lck_rw_unlock(): Invalid RW lock type: %d", type);
}

boolean_t
lck_rw_try_lock(lck_rw_t *lck, lck_rw_type_t type)
{
	if (type == LCK_RW_TYPE_SHARED)
		return lck_rw_try_lock_shared(lck);
	if (type == LCK_RW_TYPE_EXCLUSIVE)
		return lck_rw_try_lock_exclusive(lck);
	panic("lck_rw_try_lock(): Invalid RW lock type: %x", type);
	return FALSE;
}

void
lck_rw_assert(lck_rw_t *lck, unsigned int type)
{
	boolean_t shared = lck->lck_rw_shared_cnt != 0;
	boolean_t excl = !shared && (lck->lck_rw_want_excl || lck->lck_rw_want_upgrade);

	switch (type) {
	case LCK_RW_ASSERT_SHARED:
		if (shared)
			return;
		break;
	case LCK_RW_ASSERT_EXCLUSIVE:
		if (excl)
			return;
		break;
	case LCK_RW_ASSERT_HELD:
		if (shared || excl)
			return;
		break;
	default:
		break;
	}
	panic("rw lock (%p) not held (mode=%u), first word %08x", lck, type,
	    *RW_WORD(lck));
}

static void
lck_rw_clear(lck_rw_t *lck)
{
	bzero(lck, sizeof(lck_rw_t));
}

lck_rw_t *
lck_rw_alloc_init(lck_grp_t *grp, lck_attr_t *attr)
{
	lck_rw_t *lck;

	if ((lck = (lck_rw_t *)kalloc(sizeof(lck_rw_t))) != 0)
		lck_rw_init(lck, grp, attr);
	return lck;
}

void
lck_rw_free(lck_rw_t *lck, lck_grp_t *grp)
{
	lck_rw_destroy(lck, grp);
	kfree(lck, sizeof(lck_rw_t));
}

void
lck_rw_init(lck_rw_t *lck, lck_grp_t *grp, lck_attr_t *attr)
{
	lck_rw_clear(lck);
	/* Writers have priority unless the attribute asks otherwise. */
	if (attr == LCK_ATTR_NULL ||
	    (attr->lck_attr_val & LCK_ATTR_RW_SHARED_PRIORITY) == 0)
		lck->lck_rw_priv_excl = 1;
	lck_grp_reference(grp);
	lck_grp_lckcnt_incr(grp, LCK_TYPE_RW);
}

void
lck_rw_destroy(lck_rw_t *lck, lck_grp_t *grp)
{
	if (lck->lck_rw_tag == LCK_RW_TAG_DESTROYED)
		return;
	lck->lck_rw_tag = LCK_RW_TAG_DESTROYED;
	lck_grp_lckcnt_decr(grp, LCK_TYPE_RW);
	lck_grp_deallocate(grp);
}

/* ---- lock_t: the old Mach read/write lock, an lck_rw_t here ---- */

void
lock_init(lock_t *l, boolean_t can_sleep, __unused unsigned short tag0,
    __unused unsigned short tag1)
{
	(void)can_sleep;	/* every lock may sleep */
	lck_rw_clear(l);
	l->lck_rw_priv_excl = 1;
}

lock_t *
lock_alloc(boolean_t can_sleep, unsigned short tag0, unsigned short tag1)
{
	lock_t *l;

	if ((l = (lock_t *)kalloc(sizeof(lock_t))) != 0)
		lock_init(l, can_sleep, tag0, tag1);
	return l;
}

void
lock_free(lock_t *l)
{
	kfree(l, sizeof(lock_t));
}

void
lock_write(lock_t *l)
{
	lck_rw_lock_exclusive(l);
}

void
lock_read(lock_t *l)
{
	lck_rw_lock_shared(l);
}

void
lock_done(lock_t *l)
{
	(void)lck_rw_done(l);
}

void
lock_write_to_read(lock_t *l)
{
	lck_rw_lock_exclusive_to_shared(l);
}

/* Returns FALSE if the upgrade failed, in which case nothing is held. */
boolean_t
lock_read_to_write(lock_t *l)
{
	return lck_rw_lock_shared_to_exclusive(l);
}
