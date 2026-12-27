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
 * PiZXNU: self-test for threads, context switching and the return to user
 * mode. kernel_bootstrap_thread() runs it when the boot argument
 * "threadtest=1" is given (boot/qemu-threads.sh), just before bsd_init().
 * "threadtest=2" stops there with the consoles alive, for the real Pi.
 * It covers what a boot without a launchd never does: kernel preemption,
 * stack handoff between continuations, and running code in user mode.
 */

#include <mach/mach_types.h>
#include <mach/thread_status.h>
#include <mach/semaphore.h>
#include <mach/vm_statistics.h>
#include <mach/mach_vm.h>
#include <mach/clock_types.h>
#include <mach/task_server.h>
#include <mach/thread_act_server.h>
#include <pexpert/pexpert.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <kern/sched_prim.h>
#include <kern/sync_sema.h>
#include <kern/processor.h>
#include <kern/clock.h>
#include <kern/misc_protos.h>
#include <vm/vm_map.h>
#include <vm/vm_fault.h>
#include <vm/pmap.h>

#include <arm/thread.h>
#include <arm/pmap.h>

extern void	arm_thread_selftest(boolean_t hold);
extern void	arm_console_hold(boolean_t ok, const char *msg) __attribute__((noreturn));
extern kern_return_t task_create_internal(task_t, boolean_t, boolean_t, task_t *);

static int	checks, failures;
static const char	*first_failure;

static void
check(boolean_t ok, const char *what)
{
	checks++;
	if (!ok) {
		if (failures++ == 0)
			first_failure = what;
		kprintf("thread self-test: FAILED check %d: %s\n", checks, what);
	}
}

static void
sleep_ms(uint32_t ms)
{
	static int never;

	assert_wait_timeout((event_t)&never, THREAD_UNINT, ms, 1000 * NSEC_PER_USEC);
	(void)thread_block(THREAD_CONTINUE_NULL);
}

static boolean_t
start_thread(thread_continue_t fn, void *arg, integer_t pri)
{
	thread_t th;

	if (kernel_thread_start_priority(fn, arg, pri, &th) != KERN_SUCCESS)
		return FALSE;
	thread_deallocate(th);
	return TRUE;
}

/* Wait up to a second for *v to reach want. */
static boolean_t
wait_for(volatile int *v, int want)
{
	int i;

	for (i = 0; i < 100 && *v < want; i++)
		sleep_ms(10);
	return *v >= want;
}

/* ---- full switches: callee-saved registers survive blocking ---- */

#define PING_ROUNDS	500

static semaphore_t	ping_sem[2];
static volatile int	ping_bad, ping_done;

/*
 * int switch_probe(uint32_t seed, void (*fn)(int), int arg)
 * Fill r4-r6, r8, r10 and r11 from seed (Darwin lets a call change r9), call fn(arg), and return 0 if they (and
 * r7, the frame pointer) are unchanged.
 */
extern int	switch_probe(uint32_t seed, void (*fn)(int), int arg);
__asm__(
	"	.text\n"
	"	.syntax	unified\n"
	"	.align	2\n"
	"	.code	32\n"
	"	.globl	_switch_probe\n"
	"_switch_probe:\n"
	"	push	{r4-r11, lr}\n"
	"	push	{r0, r7}\n"
	"	add	r4, r0, #4\n"
	"	add	r5, r0, #5\n"
	"	add	r6, r0, #6\n"
	"	add	r8, r0, #8\n"
	"	add	r10, r0, #10\n"
	"	add	r11, r0, #11\n"
	"	mov	r3, r1\n"
	"	mov	r0, r2\n"
	"	blx	r3\n"
	"	pop	{r1, r2}\n"
	"	eor	r0, r7, r2\n"
	"	sub	r4, r4, #4\n"
	"	sub	r5, r5, #5\n"
	"	sub	r6, r6, #6\n"
	"	sub	r8, r8, #8\n"
	"	sub	r10, r10, #10\n"
	"	sub	r11, r11, #11\n"
	"	eor	r4, r4, r1\n"
	"	eor	r5, r5, r1\n"
	"	eor	r6, r6, r1\n"
	"	eor	r8, r8, r1\n"
	"	eor	r10, r10, r1\n"
	"	eor	r11, r11, r1\n"
	"	orr	r0, r0, r4\n"
	"	orr	r0, r0, r5\n"
	"	orr	r0, r0, r6\n"
	"	orr	r0, r0, r8\n"
	"	orr	r0, r0, r10\n"
	"	orr	r0, r0, r11\n"
	"	pop	{r4-r11, pc}\n"
);

static void
ping_once(int me)
{
	semaphore_signal(ping_sem[!me]);
	semaphore_wait(ping_sem[me]);
}

static void
ping_thread(void *arg, __unused wait_result_t wr)
{
	int me = (int)(uintptr_t)arg, i;

	for (i = 0; i < PING_ROUNDS; i++)
		if (switch_probe(0x1000u * (uint32_t)i + (me ? 0x51000000u : 0xA2000000u),
		    ping_once, me) != 0)
			ping_bad++;
	semaphore_signal(ping_sem[!me]);
	ping_done++;
	thread_terminate(current_thread());
}

/* ---- continuations and stack handoff ---- */

#define CONT_ROUNDS	200

static volatile int	cont_count[2], cont_done, cont_bad, cont_handoffs;
static vm_offset_t	cont_last_stack[2];
static int		cont_event[2];

static void
cont_thread(void *arg, __unused wait_result_t wr)
{
	int me = (int)(uintptr_t)arg;
	thread_t self = current_thread();
	vm_offset_t sp = (vm_offset_t)__builtin_frame_address(0);

	/* Every continuation starts on an empty stack. */
	if (sp > self->machine.kstackptr || self->machine.kstackptr - sp > 256 ||
	    self->machine.kstackptr != STACK_IKS(self->kernel_stack))
		cont_bad++;
	if (self->kernel_stack == cont_last_stack[!me])
		cont_handoffs++;
	cont_last_stack[!me] = 0;
	cont_last_stack[me] = self->kernel_stack;

	if (++cont_count[me] >= CONT_ROUNDS) {
		cont_done++;
		thread_wakeup((event_t)&cont_event[!me]);
		thread_terminate(self);
		/*NOTREACHED*/
	}
	/* The timeout only matters once the other thread is gone. */
	assert_wait_timeout((event_t)&cont_event[me], THREAD_UNINT, 1, 1000 * NSEC_PER_USEC);
	thread_wakeup((event_t)&cont_event[!me]);
	thread_block_parameter(cont_thread, arg);
	/*NOTREACHED*/
}

/* ---- kernel preemption ---- */

static volatile int	spin_stop, spin_done, spin_running;

static void
spin_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint64_t end = mach_absolute_time() + 1000000;	/* 1 s, in us */

	/* No locks or calls that would take a pending preemption themselves. */
	spin_running = 1;
	while (!spin_stop && mach_absolute_time() < end)
		;
	spin_done = 1;
	thread_terminate(current_thread());
}

/* ---- user mode ---- */

#define USER_CODE	0x10000u
#define USER_DATA	0x20000u
#define UDATA_COUNT	16	/* word index of the loop counter */

/*
 * Loops forever: r0 points at a data page, r1 is scratch. The ARM one also
 * stores r2-r12, sp and lr, so the page shows what user mode really saw.
 */
extern char	user_arm_code[], user_thumb_code[], user_code_end[];
__asm__(
	"	.text\n"
	"	.syntax	unified\n"
	"	.align	2\n"
	"	.code	32\n"
	"_user_arm_code:\n"
	"1:	stmia	r0, {r2-r12, sp, lr}\n"
	"	ldr	r1, [r0, #64]\n"
	"	add	r1, r1, #1\n"
	"	str	r1, [r0, #64]\n"
	"	b	1b\n"
	"	.code	16\n"
	"_user_thumb_code:\n"
	"2:	ldr	r1, [r0, #64]\n"
	"	adds	r1, #1\n"
	"	str	r1, [r0, #64]\n"
	"	b	2b\n"
	"	.align	2\n"
	"	.code	32\n"
	"_user_code_end:\n"
	"	.long	0\n"
);

struct user_test {
	task_t		task;
	thread_t	thread;
	uint32_t	seed;
	boolean_t	thumb;
};

static volatile uint32_t *
user_page(struct user_test *u, vm_map_offset_t va)
{
	ppnum_t pn = pmap_find_phys(u->task->map->pmap, va);

	return pn ? (volatile uint32_t *)phystokv(ptoa((pmap_paddr_t)pn)) : NULL;
}

static boolean_t
user_start(struct user_test *u)
{
	mach_vm_offset_t code = USER_CODE, data = USER_DATA;
	arm_thread_state_t ts;
	volatile uint32_t *page;
	vm_map_t map;
	unsigned int i;

	if (task_create_internal(TASK_NULL, FALSE, FALSE, &u->task) != KERN_SUCCESS)
		return FALSE;
	map = u->task->map;
	if (mach_vm_allocate(map, &code, PAGE_SIZE, VM_FLAGS_FIXED) != KERN_SUCCESS ||
	    mach_vm_allocate(map, &data, PAGE_SIZE, VM_FLAGS_FIXED) != KERN_SUCCESS ||
	    vm_fault(map, code, VM_PROT_READ | VM_PROT_WRITE, FALSE, THREAD_UNINT,
	    NULL, 0) != KERN_SUCCESS || (page = user_page(u, code)) == NULL)
		return FALSE;
	bcopy(user_arm_code, (void *)(uintptr_t)page, user_code_end - user_arm_code);
	pmap_sync_page_data_phys(pmap_find_phys(map->pmap, code));
	if (mach_vm_protect(map, code, PAGE_SIZE, FALSE,
	    VM_PROT_READ | VM_PROT_EXECUTE) != KERN_SUCCESS)
		return FALSE;
	/* Unmap it, so that the first instruction takes a prefetch abort. */
	pmap_remove(map->pmap, code, code + PAGE_SIZE);

	if (thread_create(u->task, &u->thread) != KERN_SUCCESS)
		return FALSE;
	ts.r[0] = USER_DATA;
	for (i = 1; i < 13; i++)
		ts.r[i] = u->seed + i;
	ts.sp = u->seed + 13;
	ts.lr = u->seed + 14;
	ts.pc = USER_CODE + (u->thumb ? (uint32_t)(user_thumb_code - user_arm_code) : 0);
	/* Ask for SVC mode with interrupts masked; we must get neither. */
	ts.cpsr = u->thumb ? 0xF3 : 0xD3;
	return machine_thread_set_state(u->thread, ARM_THREAD_STATE,
	    (thread_state_t)&ts, ARM_THREAD_STATE_COUNT) == KERN_SUCCESS &&
	    thread_resume(u->thread) == KERN_SUCCESS;
}

static boolean_t
user_regs_ok(struct user_test *u)
{
	arm_thread_state_t ts;
	mach_msg_type_number_t count = ARM_THREAD_STATE_COUNT;
	unsigned int i;

	/* Stops the thread at its next return to user mode, then reads. */
	if (thread_get_state(u->thread, ARM_THREAD_STATE, (thread_state_t)&ts,
	    &count) != KERN_SUCCESS)
		return FALSE;
	if (ts.r[0] != USER_DATA || ts.sp != u->seed + 13 || ts.lr != u->seed + 14 ||
	    (ts.cpsr & 0xFF) != (u->thumb ? 0x30u : 0x10u))
		return FALSE;
	for (i = 2; i < 13; i++)
		if (ts.r[i] != u->seed + i)
			return FALSE;
	return TRUE;
}

static void
user_test(void)
{
	static struct user_test ut[2] = {
		{ .seed = 0x11110000, .thumb = FALSE },
		{ .seed = 0x22220000, .thumb = TRUE },
	};
	volatile uint32_t *data[2];
	uint32_t before[2];
	boolean_t ok;
	unsigned int i, n;

	ok = user_start(&ut[0]) && user_start(&ut[1]);
	check(ok, "create two user tasks");
	if (!ok)
		return;
	sleep_ms(100);

	data[0] = user_page(&ut[0], USER_DATA);
	data[1] = user_page(&ut[1], USER_DATA);
	ok = data[0] != NULL && data[1] != NULL && data[0] != data[1];
	check(ok, "user mode faulted in its data page");
	if (ok) {
		for (i = 0; i < 2; i++)
			before[i] = data[i][UDATA_COUNT];
		sleep_ms(200);
		/* Same virtual addresses, different ASIDs, sharing the CPU. */
		check(before[0] != 0 && data[0][UDATA_COUNT] != before[0],
		    "ARM user code runs and is rescheduled");
		check(before[1] != 0 && data[1][UDATA_COUNT] != before[1],
		    "Thumb user code runs and is rescheduled");
		for (i = 0, n = 0; i < 13; i++)
			n += data[0][i] == ut[0].seed + 2 + i;
		check(n == 13, "user mode sees its own r2-r12, sp, lr");
	}
	check(user_regs_ok(&ut[0]), "ARM thread's saved registers and mode");
	check(user_regs_ok(&ut[1]), "Thumb thread's saved registers and mode");

	for (i = 0; i < 2; i++) {
		check(task_terminate_internal(ut[i].task) == KERN_SUCCESS,
		    "terminate a running user task");
		thread_deallocate(ut[i].thread);
		task_deallocate(ut[i].task);
	}
	sleep_ms(50);
}

/* ---- large pages ---- */

extern vm_offset_t	arm_contiguous_memory(vm_size_t size, uint32_t *physical);
extern uint32_t		pmap_large_made, pmap_large_split;

#define LARGE_VA	0x00200000u
#define LARGE		0x10000u

/* The words at the start of a program's 32 pages: do they say 0x100 + page? */
static boolean_t
pages_right(pmap_t pmap, uint32_t missing)
{
	boolean_t ok = TRUE, s = ml_set_interrupts_enabled(FALSE);
	uint32_t i;

	/* No thread switch and no fault in here. */
	pmap_switch(pmap);
	for (i = 0; i < 32; i++) {
		if (i != missing && *(volatile uint32_t *)(LARGE_VA +
		    i * PAGE_SIZE + 4 * i) != 0x100 + i)
			ok = FALSE;
	}
	pmap_switch(kernel_pmap);
	(void)ml_set_interrupts_enabled(s);
	return ok;
}

static boolean_t
translations_right(pmap_t pmap, uint32_t physical, uint32_t missing)
{
	uint32_t i;

	for (i = 0; i < 32; i++) {
		if (pmap_find_phys(pmap, LARGE_VA + i * PAGE_SIZE) !=
		    (i == missing ? 0 : atop(physical) + i))
			return FALSE;
	}
	return TRUE;
}

static void
large_page_test(void)
{
	uint32_t physical, made = pmap_large_made, split = pmap_large_split, i;
	vm_offset_t memory = arm_contiguous_memory(3 * LARGE, &physical);
	pmap_t pmap = pmap_create(0, FALSE);
	boolean_t s;

	check(memory != 0 && pmap != PMAP_NULL, "memory for large pages");
	if (memory == 0 || pmap == PMAP_NULL)
		return;
	memory += -physical & (LARGE - 1);
	physical += -physical & (LARGE - 1);
	for (i = 0; i < 32; i++)
		*(volatile uint32_t *)(memory + i * PAGE_SIZE + 4 * i) = 0x100 + i;

	/* One short of two large pages, then the last. */
	for (i = 0; i < 31; i++)
		pmap_enter(pmap, LARGE_VA + i * PAGE_SIZE, atop(physical) + i,
		    VM_PROT_READ | VM_PROT_WRITE, 0, TRUE);
	check(pmap_large_made == made + 1, "16 pages become a large one");
	check(translations_right(pmap, physical, 31) && pages_right(pmap, 31),
	    "a large page beside small ones");
	pmap_enter(pmap, LARGE_VA + i * PAGE_SIZE, atop(physical) + i,
	    VM_PROT_READ | VM_PROT_WRITE, 0, TRUE);
	check(pmap_large_made == made + 2 && pmap_large_split == split &&
	    translations_right(pmap, physical, 32) && pages_right(pmap, 32),
	    "two large pages");

	/* Writing through one of them. */
	s = ml_set_interrupts_enabled(FALSE);
	pmap_switch(pmap);
	*(volatile uint32_t *)(LARGE_VA + 0x5800) = 0x12345678;
	pmap_switch(kernel_pmap);
	(void)ml_set_interrupts_enabled(s);
	check(*(volatile uint32_t *)(memory + 0x5800) == 0x12345678,
	    "write to a large page");

	/* Taking a page out of the middle, and putting it back. */
	pmap_remove(pmap, LARGE_VA + 3 * PAGE_SIZE, LARGE_VA + 4 * PAGE_SIZE);
	check(pmap_large_split == split + 1 && pmap->stats.resident_count == 31 &&
	    translations_right(pmap, physical, 3) && pages_right(pmap, 3),
	    "unmap a part of a large page");
	pmap_enter(pmap, LARGE_VA + 3 * PAGE_SIZE, atop(physical) + 3,
	    VM_PROT_READ | VM_PROT_WRITE, 0, TRUE);
	check(pmap_large_made == made + 3 && translations_right(pmap, physical, 32) &&
	    pages_right(pmap, 32), "the large page comes back");

	/* Another page in its place: must not look like a large one. */
	pmap_enter(pmap, LARGE_VA + 3 * PAGE_SIZE, atop(physical) + 4,
	    VM_PROT_READ | VM_PROT_WRITE, 0, TRUE);
	check(pmap_find_phys(pmap, LARGE_VA + 3 * PAGE_SIZE) == atop(physical) + 4 &&
	    pages_right(pmap, 3), "a strange page in a large one's place");

	pmap_protect(pmap, LARGE_VA + LARGE, LARGE_VA + LARGE + PAGE_SIZE,
	    VM_PROT_READ);
	check(translations_right(pmap, physical, 32) == FALSE &&
	    pmap_find_phys(pmap, LARGE_VA + LARGE) == atop(physical) + 16 &&
	    pages_right(pmap, 3), "protect a part of a large page");
	pmap_page_protect(atop(physical) + 20, VM_PROT_NONE);
	check(pmap_find_phys(pmap, LARGE_VA + 20 * PAGE_SIZE) == 0 &&
	    pmap_find_phys(pmap, LARGE_VA + 21 * PAGE_SIZE) == atop(physical) + 21,
	    "take a page from all its users");
	pmap_remove(pmap, LARGE_VA, LARGE_VA + 2 * LARGE);
	check(pmap->stats.resident_count == 0 && pmap->stats.wired_count == 0,
	    "unmap large pages");
	pmap_destroy(pmap);
}

/* ---- the lot ---- */

void
arm_thread_selftest(boolean_t hold)
{
	static char result[80];
	volatile uint32_t word = 1;
	uint32_t v, strex_failed;
	uint64_t t0;
	integer_t pri = current_thread()->sched_pri;

	kprintf("thread self-test: start (priority %d)\n", pri);

	/* Needs SCTLR.U; only real hardware tells the difference. */
	{
		static uint8_t bytes[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
		volatile uint8_t *p = bytes;
		uint32_t w, h;

		__asm__ volatile("ldr %0, [%1]" : "=r"(w) : "r"(p + 2) : "memory");
		__asm__ volatile("ldrh %0, [%1]" : "=r"(h) : "r"(p + 5) : "memory");
		check(w == 0x05040302 && h == 0x0605, "unaligned loads");
	}

	check(semaphore_create(kernel_task, &ping_sem[0], SYNC_POLICY_FIFO, 0) ==
	    KERN_SUCCESS && semaphore_create(kernel_task, &ping_sem[1],
	    SYNC_POLICY_FIFO, 0) == KERN_SUCCESS, "create semaphores");
	check(start_thread(ping_thread, (void *)0, MINPRI_KERNEL) &&
	    start_thread(ping_thread, (void *)1, MINPRI_KERNEL), "start ping threads");
	check(wait_for(&ping_done, 2), "threads block and wake each other");
	check(ping_bad == 0, "callee-saved registers survive a switch");

	check(start_thread(cont_thread, (void *)0, MINPRI_KERNEL) &&
	    start_thread(cont_thread, (void *)1, MINPRI_KERNEL), "start continuation threads");
	check(wait_for(&cont_done, 2), "threads block with a continuation");
	check(cont_bad == 0, "continuations start on an empty stack");
	check(cont_handoffs > 0, "stack handoff");

	/* An interrupt between LDREX and STREX makes the STREX fail. */
	__asm__ volatile("ldrex %0, [%1]" : "=&r"(v) : "r"(&word) : "memory");
	for (t0 = mach_absolute_time(); mach_absolute_time() - t0 < 50000; )
		;
	__asm__ volatile("strex %0, %1, [%2]" : "=&r"(strex_failed) :
	    "r"(v + 1), "r"(&word) : "memory");
	check(strex_failed == 1 && word == 1, "interrupts clear the exclusive monitor");

	/* A lower-priority thread that never yields must not delay our wakeup. */
	check(start_thread(spin_thread, NULL, MINPRI_KERNEL), "start spinning thread");
	t0 = mach_absolute_time();
	sleep_ms(50);
	t0 = mach_absolute_time() - t0;
	check(spin_running && !spin_done && t0 < 200000, "kernel preemption");
	spin_stop = 1;
	check(wait_for(&spin_done, 1), "preempted thread resumes");

	user_test();
	large_page_test();

	kprintf("thread self-test: woke after %d us, %d handoffs\n", (int)t0, cont_handoffs);
	if (failures)
		snprintf(result, sizeof(result),
		    "thread self-test: FAILED %d of %d checks (first: %s)",
		    failures, checks, first_failure);
	else
		snprintf(result, sizeof(result), "thread self-test: ok (%d checks)", checks);
	kprintf("%s\n", result);
	if (hold)
		arm_console_hold(failures == 0, result);
}
