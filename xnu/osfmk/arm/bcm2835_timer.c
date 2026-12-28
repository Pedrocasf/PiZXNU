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
 * PiZXNU: BCM2835 system timer and ARM interrupt controller registers.
 *
 * The system timer is a free-running 1 MHz counter (64 bits, read through
 * CLO/CHI) with four 32-bit compare registers. A compare match sets its
 * bit in CS and raises GPU interrupt 0-3; those appear in IRQ_PENDING1 of
 * the ARM interrupt controller.
 *
 * No kernel dependencies beyond CP15 barriers, so the early kernel's
 * self-test (timer_test.c) runs the same code as the kernel's rtclock.
 */

#include <stdint.h>
#include <pexpert/arm/bcm2835.h>
#include <arm/early_io.h>
#include <arm/proc_reg.h>
#include <arm/bcm2835_timer.h>

static inline volatile uint32_t *
reg32(uint32_t phys)
{
	return (volatile uint32_t *)ARM_EARLY_IO_P2V(phys);
}

/* 64-bit free-running microseconds, read without tearing. */
uint64_t
arm_systimer_now(void)
{
	uint32_t hi, lo, hi2;

	do {
		arm_dsb();
		hi = *reg32(BCM2835_SYSTIMER_BASE + SYSTIMER_CHI);
		arm_dsb();
		lo = *reg32(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO);
		arm_dsb();
		hi2 = *reg32(BCM2835_SYSTIMER_BASE + SYSTIMER_CHI);
	} while (hi != hi2);
	return ((uint64_t)hi << 32) | lo;
}

uint32_t
arm_systimer_read_compare(int n)
{
	return *reg32(BCM2835_SYSTIMER_BASE + SYSTIMER_C0 + 4 * n);
}

void
arm_systimer_write_compare(int n, uint32_t value)
{
	arm_dsb();
	*reg32(BCM2835_SYSTIMER_BASE + SYSTIMER_C0 + 4 * n) = value;
	arm_dsb();
}

uint32_t
arm_systimer_irq_status(void)
{
	return *reg32(BCM2835_SYSTIMER_BASE + SYSTIMER_CS);
}

void
arm_systimer_ack(uint32_t bits)
{
	arm_dsb();
	*reg32(BCM2835_SYSTIMER_BASE + SYSTIMER_CS) = bits;
	arm_dsb();
}

void
arm_irq_enable1(uint32_t bits)
{
	arm_dsb();
	*reg32(BCM2835_IRQ_BASE + ARMCTRL_IRQ_ENABLE1) = bits;
	arm_dsb();
}

/* The same for GPU interrupts 32 to 63. */
void
arm_irq_enable2(uint32_t bits)
{
	arm_dsb();
	*reg32(BCM2835_IRQ_BASE + ARMCTRL_IRQ_ENABLE2) = bits;
	arm_dsb();
}

uint32_t
arm_irq_pending2(void)
{
	uint32_t pending;

	arm_dsb();
	pending = *reg32(BCM2835_IRQ_BASE + ARMCTRL_IRQ_PENDING2);
	arm_dsb();
	return pending;
}

void
arm_irq_disable1(uint32_t bits)
{
	arm_dsb();
	*reg32(BCM2835_IRQ_BASE + ARMCTRL_IRQ_DISABLE1) = bits;
	arm_dsb();
}

void
arm_irq_disable2(uint32_t bits)
{
	arm_dsb();
	*reg32(BCM2835_IRQ_BASE + ARMCTRL_IRQ_DISABLE2) = bits;
	arm_dsb();
}

/*
 * Reads of two peripherals can come back swapped (BCM2835 ARM Peripherals,
 * 1.3), and an interrupt may come right after a read of another one.
 */
uint32_t
arm_irq_pending1(void)
{
	uint32_t pending;

	arm_dsb();
	pending = *reg32(BCM2835_IRQ_BASE + ARMCTRL_IRQ_PENDING1);
	arm_dsb();
	return pending;
}

uint32_t
arm_irq_enabled1(void)
{
	return *reg32(BCM2835_IRQ_BASE + ARMCTRL_IRQ_ENABLE1);
}
