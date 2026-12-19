/*
 * Copyright (c) 2003-2008 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: ARM commpage interface for the kernel.
 *
 * The commpage sits at _COMM_PAGE32_BASE_ADDRESS (0xFFFF4000), in the half
 * of the address space TTBR1 translates (the kernel's), mapped user-readable.
 * 1504's vm_shared_region.c maps commpages through each task's vm_map, as on
 * i386/PowerPC; on ARM that address is above the user map's limit, so the
 * pmap will provide it instead (osfmk/arm/commpage/commpage.c, phase 3).
 */
#ifndef _ARM_COMMPAGE_H
#define _ARM_COMMPAGE_H

#ifndef	__ASSEMBLER__
#include <stdint.h>

extern	char	*commPagePtr32;		/* kernel virtual address of the commpage */

extern	void	commpage_set_timestamp(uint64_t abstime, uint64_t secs, uint32_t ticks_per_sec);
#define	commpage_disable_timestamp()	commpage_set_timestamp(0, 0, 0)
#define	commpage_set_memory_pressure(pressure)
extern	void	commpage_set_spin_count(unsigned int count);

#endif	/* __ASSEMBLER__ */

#endif /* _ARM_COMMPAGE_H */
