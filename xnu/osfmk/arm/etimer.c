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
 * PiZXNU: the event timer queue, as PowerPC's etimer.c does it for its
 * decrementer. timer_call.c assigns a deadline to this CPU's queue; the
 * next deadline is programmed into system timer compare 1 by
 * etimer_resync_deadlines() through setPop().
 */

#include <mach/mach_types.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/timer_queue.h>
#include <kern/processor.h>
#include <kern/macro_help.h>
#include <kern/spl.h>
#include <kern/etimer.h>

#include <machine/machine_routines.h>
#include <arm/cpu_data_internal.h>
#include <arm/rtclock.h>
#include <arm/proc_reg.h>

void
etimer_intr(int inuser, uint64_t iaddr)
{
	uint64_t abstime;
	rtclock_timer_t *mytimer;
	struct cpu_data *cpu = arm_cpu_datap();

	(void)inuser;
	(void)iaddr;

	mytimer = &cpu->rtclock_timer;

	abstime = mach_absolute_time();

	/* has a pending clock timer expired? */
	if (mytimer->deadline <= abstime) {
		mytimer->has_expired = TRUE;
		mytimer->deadline = timer_queue_expire(&mytimer->queue, abstime);
		mytimer->has_expired = FALSE;
	}

	/* schedule our next deadline */
	cpu->rtcPop = EndOfAllTime;
	etimer_resync_deadlines();
}

/* Set the clock deadline. */
void
etimer_set_deadline(uint64_t deadline)
{
	rtclock_timer_t *mytimer;
	spl_t s;
	struct cpu_data *cpu;

	s = splclock();
	cpu = arm_cpu_datap();
	mytimer = &cpu->rtclock_timer;
	mytimer->deadline = deadline;

	etimer_resync_deadlines();

	splx(s);
}

/*
 * Re-evaluate the outstanding deadlines and select the most proximate.
 * Called at splclock.
 */
void
etimer_resync_deadlines(void)
{
	uint64_t deadline;
	rtclock_timer_t *mytimer;
	spl_t s = splclock();
	struct cpu_data *cpu = arm_cpu_datap();

	deadline = ~0ULL;

	/* if we have a clock timer set sooner, pop on that */
	mytimer = &cpu->rtclock_timer;
	if (!mytimer->has_expired && mytimer->deadline > 0)
		deadline = mytimer->deadline;

	if (deadline > 0 && deadline <= cpu->rtcPop) {
		int decr;
		uint64_t now;

		now = mach_absolute_time();
		decr = setPop(deadline);

		if (deadline < now)
			cpu->rtcPop = now + (uint64_t)decr;
		else
			cpu->rtcPop = deadline;
	}
	splx(s);
}

queue_t
timer_queue_assign(uint64_t deadline)
{
	struct cpu_data *cpu = arm_cpu_datap();
	rtclock_timer_t *timer;

	if (cpu->cpu_running) {
		timer = &cpu->rtclock_timer;

		if (deadline < timer->deadline)
			etimer_set_deadline(deadline);
	} else {
		timer = &cpu_data_master.rtclock_timer;
	}

	return &timer->queue;
}

void
timer_queue_cancel(queue_t queue, uint64_t deadline, uint64_t new_deadline)
{
	if (queue == &arm_cpu_datap()->rtclock_timer.queue) {
		if (deadline < new_deadline)
			etimer_set_deadline(new_deadline);
	}
}
