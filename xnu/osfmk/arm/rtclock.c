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
 * PiZXNU: the machine-dependent half of the clock system.
 *
 * Timebase: the BCM2835 system timer's 1 MHz free-running counter, so
 * absolute time is microseconds and mach_timebase_info is 1000/1.
 * Compare 1 is armed to the next event-timer deadline; etimer.c keeps the
 * deadline and calls setPop().
 */

#include <mach/mach_types.h>
#include <mach/boolean.h>
#include <mach/clock_types.h>
#include <mach/mach_time.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/processor.h>
#include <kern/macro_help.h>
#include <kern/spl.h>
#include <kern/etimer.h>
#include <kern/timer_queue.h>
#include <kern/timer.h>
#include <kern/lock.h>
#include <kern/misc_protos.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>

#include <arm/cpu_data_internal.h>
#include <arm/rtclock.h>
#include <arm/proc_reg.h>
#include <arm/bcm2835_timer.h>
#include <arm/commpage/commpage.h>
#include <pexpert/arm/bcm2835.h>

int		rtclock_config(void);
int		rtclock_init(void);
int		setPop(uint64_t time);
void		etimer_intr(int inuser, uint64_t iaddr);
extern void	arm_console_tick_start(void);

clock_frequency_info_t	gPEClockFrequencyInfo;

static uint32_t		rtclock_sec_divisor = BCM2835_SYSTIMER_HZ;
static mach_timebase_info_data_t rtclock_timebase_const = { 1000, 1 };

decl_simple_lock_data(static, rtclock_lock)

/*
 * Configure the clock device: no timebase callback needed, the frequency
 * is fixed by the hardware. machine_init() calls this before clock_init().
 */
int
rtclock_config(void)
{
	simple_lock_init(&rtclock_lock, 0);

	rtclock_sec_divisor = BCM2835_SYSTIMER_HZ;
	rtclock_timebase_const.numer = 1000;	/* 1 tick = 1 us = 1000 ns */
	rtclock_timebase_const.denom = 1;

	/* Values for sysctl hw.*; the ARM starts at 700 MHz.
	   BCM2835PlatformExpert asks for more, and corrects the CPU's here. */
	gPEClockFrequencyInfo.timebase_frequency_hz = BCM2835_SYSTIMER_HZ;
	gPEClockFrequencyInfo.timebase_frequency_num = 1;
	gPEClockFrequencyInfo.timebase_frequency_den = 1;
	gPEClockFrequencyInfo.dec_clock_rate_hz = BCM2835_SYSTIMER_HZ;
	gPEClockFrequencyInfo.cpu_clock_rate_hz = 700000000;
	gPEClockFrequencyInfo.cpu_frequency_hz = 700000000;
	gPEClockFrequencyInfo.cpu_frequency_min_hz = 700000000;
	gPEClockFrequencyInfo.cpu_frequency_max_hz = 1000000000ULL;
	gPEClockFrequencyInfo.bus_clock_rate_hz = 250000000;
	gPEClockFrequencyInfo.bus_clock_rate_num = 250000000;
	gPEClockFrequencyInfo.bus_clock_rate_den = 1;
	gPEClockFrequencyInfo.bus_to_cpu_rate_num = 14;	/* 700 / 250 */
	gPEClockFrequencyInfo.bus_to_cpu_rate_den = 5;
	gPEClockFrequencyInfo.bus_to_dec_rate_num = 1;
	gPEClockFrequencyInfo.bus_to_dec_rate_den = 250;
	gPEClockFrequencyInfo.bus_frequency_hz = 250000000;
	gPEClockFrequencyInfo.bus_frequency_min_hz = 250000000;
	gPEClockFrequencyInfo.bus_frequency_max_hz = 250000000;
	gPEClockFrequencyInfo.mem_frequency_hz = 400000000;
	gPEClockFrequencyInfo.mem_frequency_min_hz = 400000000;
	gPEClockFrequencyInfo.mem_frequency_max_hz = 400000000;

	/* Compare 1 (GPU IRQ 1) is the event timer. */
	arm_systimer_ack(SYSTIMER_CS_M0 | SYSTIMER_CS_M1 | SYSTIMER_CS_M2 | SYSTIMER_CS_M3);
	arm_irq_disable1(BCM2835_IRQ_SYSTIMER0 | BCM2835_IRQ_SYSTIMER1 |
	    BCM2835_IRQ_SYSTIMER2 | BCM2835_IRQ_SYSTIMER3);
	arm_irq_enable1(BCM2835_IRQ_SYSTIMER1);
	arm_console_tick_start();

	ml_init_lock_timeout();
	clock_timebase_init();

	return 1;
}

/*
 * Start the event timer. clock_init() calls this on each processor; there
 * is one, and it has a deadline only when the scheduler sets one.
 */
int
rtclock_init(void)
{
	etimer_resync_deadlines();
	return 1;
}

/* Program compare 1 for an absolute time; returns the delta in ticks. */
int
setPop(uint64_t time)
{
	uint64_t now = arm_systimer_now();
	uint64_t delta;

	if (time == 0 || time == EndOfAllTime) {
		delta = 0x7FFFFFFFULL;		/* far enough: 35 minutes */
	} else if (time <= now) {
		delta = 10;			/* already due: fire at the minimum */
	} else {
		delta = time - now;
		if (delta < 10)
			delta = 10;
		else if (delta > 0x7FFFFFFFULL)
			delta = 0x7FFFFFFFULL;
	}

	/*
	 * The timer matches only when the counter equals the compare value. If
	 * the counter got there before the write did, the next match is 71
	 * minutes away, so check, and try again further ahead.
	 */
	for (;;) {
		arm_systimer_write_compare(1, (uint32_t)(now + delta));
		if (arm_systimer_now() < now + delta ||
		    (arm_systimer_irq_status() & SYSTIMER_CS_M1))
			break;
		now = arm_systimer_now();
		if (delta < 1000)
			delta *= 2;
	}
	return (int)delta;
}

/* The event timer interrupt: acknowledge compare 1 and run the queue. */
void
rtclock_intr(void)
{
	uint32_t status = arm_systimer_irq_status();

	if (status & SYSTIMER_CS_M1) {
		arm_systimer_ack(SYSTIMER_CS_M1);
		etimer_intr(0, 0);
	}
}

/* ---- timebase and conversions ---- */

uint64_t
mach_absolute_time(void)
{
	return arm_systimer_now();
}

void
clock_timebase_info(mach_timebase_info_t info)
{
	spl_t s;

	s = splclock();
	simple_lock(&rtclock_lock);
	*info = rtclock_timebase_const;
	simple_unlock(&rtclock_lock);
	splx(s);
}

void
clock_interval_to_absolutetime_interval(uint32_t interval,
    uint32_t scale_factor, uint64_t *result)
{
	uint64_t nanosecs = (uint64_t)interval * scale_factor;
	uint64_t t64;
	uint32_t divisor;

	*result = (t64 = nanosecs / NSEC_PER_SEC) *
	    (divisor = rtclock_sec_divisor);
	nanosecs -= (t64 * NSEC_PER_SEC);
	*result += (nanosecs * divisor) / NSEC_PER_SEC;
}

void
absolutetime_to_microtime(uint64_t abstime, uint32_t *secs,
    uint32_t *microsecs)
{
	uint64_t t64;
	uint32_t divisor;

	*secs = t64 = abstime / (divisor = rtclock_sec_divisor);
	abstime -= (t64 * divisor);
	*microsecs = (abstime * USEC_PER_SEC) / divisor;
}

void
absolutetime_to_nanotime(uint64_t abstime, uint32_t *secs,
    uint32_t *nanosecs)
{
	uint64_t t64;
	uint32_t divisor;

	*secs = t64 = abstime / (divisor = rtclock_sec_divisor);
	abstime -= (t64 * divisor);
	*nanosecs = (abstime * NSEC_PER_SEC) / divisor;
}

void
nanotime_to_absolutetime(uint32_t secs, uint32_t nanosecs, uint64_t *result)
{
	uint32_t divisor = rtclock_sec_divisor;

	*result = ((uint64_t)secs * divisor) +
	    ((uint64_t)nanosecs * divisor) / NSEC_PER_SEC;
}

void
absolutetime_to_nanoseconds(uint64_t abstime, uint64_t *result)
{
	uint64_t t64;
	uint32_t divisor;

	*result = (t64 = abstime / (divisor = rtclock_sec_divisor)) * NSEC_PER_SEC;
	abstime -= (t64 * divisor);
	*result += (abstime * NSEC_PER_SEC) / divisor;
}

void
nanoseconds_to_absolutetime(uint64_t nanosecs, uint64_t *result)
{
	uint64_t t64;
	uint32_t divisor;

	*result = (t64 = nanosecs / NSEC_PER_SEC) *
	    (divisor = rtclock_sec_divisor);
	nanosecs -= (t64 * NSEC_PER_SEC);
	*result += (nanosecs * divisor) / NSEC_PER_SEC;
}

void
clock_get_system_microtime(uint32_t *secs, uint32_t *microsecs)
{
	uint64_t now, t64;
	uint32_t divisor;

	now = mach_absolute_time();

	*secs = t64 = now / (divisor = rtclock_sec_divisor);
	now -= (t64 * divisor);
	*microsecs = (now * USEC_PER_SEC) / divisor;
}

void
clock_get_system_nanotime(uint32_t *secs, uint32_t *nanosecs)
{
	uint64_t now, t64;
	uint32_t divisor;

	now = mach_absolute_time();

	*secs = t64 = now / (divisor = rtclock_sec_divisor);
	now -= (t64 * divisor);
	*nanosecs = (now * NSEC_PER_SEC) / divisor;
}

/*
 * commpage_set_timestamp() lives in osfmk/arm/commpage (phase 5): the
 * commpage timebase is written there once the commpage is populated.
 */
void
clock_gettimeofday_set_commpage(uint64_t abstime, uint64_t epoch,
    uint64_t offset, uint32_t *secs, uint32_t *microsecs)
{
	uint64_t t64, now = abstime;

	simple_lock(&rtclock_lock);

	now += offset;

	*secs = t64 = now / rtclock_sec_divisor;
	now -= (t64 * rtclock_sec_divisor);
	*microsecs = (now * USEC_PER_SEC) / rtclock_sec_divisor;

	*secs += (uint32_t)epoch;

	commpage_set_timestamp(abstime - now, *secs, rtclock_sec_divisor);

	simple_unlock(&rtclock_lock);
}

void
machine_delay_until(uint64_t deadline)
{
	while (mach_absolute_time() < deadline)
		;
}

/* ---- 32-bit hi/lo timers (kern/timer.c) ---- */

void
timer_update(timer_t timer, uint32_t high, uint32_t low)
{
	volatile uint32_t *high_check = &timer->high_bits_check;
	volatile uint32_t *lowp = &timer->low_bits;
	volatile uint32_t *highp = &timer->high_bits;

	*high_check = high;
	arm_dsb();
	*lowp = low;
	arm_dsb();
	*highp = high;
	arm_dsb();
}

uint64_t
timer_grab(timer_t timer)
{
	volatile uint32_t *lowp = &timer->low_bits;
	volatile uint32_t *highp = &timer->high_bits;
	volatile uint32_t *high_check = &timer->high_bits_check;
	uint32_t high, low;

	for (;;) {
		high = *highp;
		arm_dsb();
		low = *lowp;
		arm_dsb();
		if (high == *high_check)
			break;
	}
	return ((uint64_t)high << 32) | low;
}
