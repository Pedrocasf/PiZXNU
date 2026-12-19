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
 * PiZXNU: self-test for bcm2835_timer.c, linked only into the early kernel
 * (early kernel has IRQs masked, so the timer match is seen as pending in
 * the interrupt controller rather than as an exception). `make test`
 * checks it on QEMU. It verifies:
 *
 *   - the 64-bit CLO/CHI counter advances and the microsecond delay works
 *   - compare 1 raises CS.M1 and the interrupt controller's GPU IRQ 1
 *     while enabled, and clears when CS is acknowledged
 *   - a compare value already in the past does not fire
 *   - ENABLE1/DISABLE1 gate the pending bit
 */

#include <stdint.h>
#include <pexpert/arm/bcm2835.h>
#include <arm/bcm2835_timer.h>

int arm_timer_selftest(unsigned int *failed);

void pe_arm_delay_us(uint32_t us);

static unsigned int checks;

static void
check(int cond, unsigned int *failed)
{
	checks++;
	if (!cond && *failed == 0)
		*failed = checks;
}

#define CHECK(c)	check((c) != 0, failed)

int
arm_timer_selftest(unsigned int *failed)
{
	uint64_t t0, t1, start;
	uint32_t now;

	checks = 0;

	/* The free-running counter advances, and a delay takes time. */
	t0 = arm_systimer_now();
	pe_arm_delay_us(200);
	t1 = arm_systimer_now();
	CHECK(t1 > t0);
	CHECK(t1 - t0 >= 100);		/* QEMU virtual time; allow scheduling slack */
	CHECK((uint32_t)t1 != (uint32_t)t0);

	/* High/low read loop is internally consistent. */
	t0 = arm_systimer_now();
	t1 = arm_systimer_now();
	CHECK(t1 >= t0);
	CHECK(t1 - t0 < 1000000);	/* two back-to-back reads, not a wrapped timer */

	/* Disabled: pending does not show and the enable register reads 0. */
	arm_irq_disable1(BCM2835_IRQ_SYSTIMER1);
	CHECK((arm_irq_enabled1() & BCM2835_IRQ_SYSTIMER1) == 0);
	arm_systimer_ack(SYSTIMER_CS_M1);

	/* Compare 1 in the near future goes pending, then clears on ack. */
	now = (uint32_t)arm_systimer_now();
	arm_systimer_write_compare(1, now + 1000);
	CHECK(arm_systimer_read_compare(1) == now + 1000);
	arm_irq_enable1(BCM2835_IRQ_SYSTIMER1);
	CHECK((arm_irq_enabled1() & BCM2835_IRQ_SYSTIMER1) != 0);
	CHECK((arm_irq_pending1() & BCM2835_IRQ_SYSTIMER1) == 0);

	start = arm_systimer_now();
	while ((arm_systimer_irq_status() & SYSTIMER_CS_M1) == 0) {
		if (arm_systimer_now() - start > 200000)	/* 200 ms */
			break;
	}
	CHECK((arm_systimer_irq_status() & SYSTIMER_CS_M1) != 0);
	CHECK((arm_irq_pending1() & BCM2835_IRQ_SYSTIMER1) != 0);

	arm_systimer_ack(SYSTIMER_CS_M1);
	CHECK((arm_systimer_irq_status() & SYSTIMER_CS_M1) == 0);
	CHECK((arm_irq_pending1() & BCM2835_IRQ_SYSTIMER1) == 0);

	/* Disabling hides a pending interrupt from the controller output. */
	now = (uint32_t)arm_systimer_now();
	arm_systimer_write_compare(1, now + 500);
	start = arm_systimer_now();
	while ((arm_systimer_irq_status() & SYSTIMER_CS_M1) == 0) {
		if (arm_systimer_now() - start > 200000)
			break;
	}
	arm_irq_disable1(BCM2835_IRQ_SYSTIMER1);
	CHECK((arm_irq_pending1() & BCM2835_IRQ_SYSTIMER1) == 0);
	arm_irq_enable1(BCM2835_IRQ_SYSTIMER1);
	CHECK((arm_irq_pending1() & BCM2835_IRQ_SYSTIMER1) != 0);
	arm_systimer_ack(SYSTIMER_CS_M1);
	arm_irq_disable1(BCM2835_IRQ_SYSTIMER1);

	/*
	 * The compare registers match on equality of the 32-bit counter, so a
	 * value already in the past does not fire now: it waits for the
	 * counter to wrap (71.6 minutes later). Just check it stays quiet.
	 */
	arm_irq_enable1(BCM2835_IRQ_SYSTIMER1);
	now = (uint32_t)arm_systimer_now();
	arm_systimer_write_compare(1, now - 1000);
	pe_arm_delay_us(200);
	CHECK((arm_systimer_irq_status() & SYSTIMER_CS_M1) == 0);
	CHECK((arm_irq_pending1() & BCM2835_IRQ_SYSTIMER1) == 0);
	arm_irq_disable1(BCM2835_IRQ_SYSTIMER1);

	return (int)checks;
}
