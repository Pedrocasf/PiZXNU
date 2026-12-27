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
 * PiZXNU: BCM2835 system timer and ARM interrupt controller (bcm2835_timer.c).
 */
#ifndef _ARM_BCM2835_TIMER_H_
#define _ARM_BCM2835_TIMER_H_

#include <stdint.h>

extern uint64_t	arm_systimer_now(void);
extern uint32_t	arm_systimer_read_compare(int n);
extern void	arm_systimer_write_compare(int n, uint32_t value);
extern uint32_t	arm_systimer_irq_status(void);
extern void	arm_systimer_ack(uint32_t bits);

extern void	arm_irq_enable1(uint32_t bits);
extern void	arm_irq_enable2(uint32_t bits);
extern void	arm_irq_disable2(uint32_t bits);
extern uint32_t	arm_irq_pending2(void);
extern void	arm_irq_disable1(uint32_t bits);
extern uint32_t	arm_irq_pending1(void);
extern uint32_t	arm_irq_enabled1(void);

#endif /* _ARM_BCM2835_TIMER_H_ */
