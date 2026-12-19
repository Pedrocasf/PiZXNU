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
 * PiZXNU: ARM real-time clock and event timer.
 *
 * The BCM2835 system timer's free-running 1 MHz counter is the timebase:
 * one tick is one microsecond, so mach_absolute_time() is microseconds and
 * the timebase constant is 1000/1 nanoseconds. Compare 1 (GPU IRQ 1) is
 * the event-timer interrupt; rtclock_intr() handles it from the IRQ vector.
 */
#ifndef _ARM_RTCLOCK_H_
#define _ARM_RTCLOCK_H_

#include <stdint.h>

extern int	rtclock_config(void);
extern int	rtclock_init(void);
extern void	rtclock_intr(void);

extern uint64_t	mach_absolute_time(void);
extern int	setPop(uint64_t time);

#endif /* _ARM_RTCLOCK_H_ */
