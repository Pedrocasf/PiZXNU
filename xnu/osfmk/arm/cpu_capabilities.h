/*
 * Copyright (c) 2000-2006 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: ARM CPU capability bits and commpage layout.
 *
 * The commpage address (0xFFFF4000) and the first fields' offsets are the
 * ones later public ARM xnu uses (xnu-4903 osfmk/arm/cpu_capabilities.h).
 * Whether iOS 4.2.1's libSystem expects the same offsets is not verified yet:
 * phase 5 checks them against its dyld/libSystem.
 */
#ifdef	PRIVATE

#ifndef _ARM_CPU_CAPABILITIES_H
#define _ARM_CPU_CAPABILITIES_H

#ifndef	__ASSEMBLER__
#include <stdint.h>
#ifdef KERNEL_PRIVATE
#include <mach/vm_types.h>
#endif
#endif

/* Bits in _cpu_capabilities */
#define	kCache32			0x00000010	/* cache line size is 32 bytes */
#define	kCache64			0x00000020	/* cache line size is 64 bytes */
#define	kCache128			0x00000040	/* cache line size is 128 bytes */
#define	kFastThreadLocalStorage		0x00000080	/* TLS pointer in a user-readable register */
#define	kHasNeon			0x00000100	/* Advanced SIMD */
#define	kHasVfp				0x00000400	/* VFP */
#define	kUP				0x00008000	/* set if (kNumCPUs == 1) */
#define	kNumCPUs			0x00FF0000	/* number of CPUs (see _NumCPUs() below) */
#define	kNumCPUsShift			16

#ifndef	__ASSEMBLER__
#include <sys/cdefs.h>

__BEGIN_DECLS
extern int  _get_cpu_capabilities( void );
__END_DECLS

__inline static
int _NumCPUs( void )
{
	return (_get_cpu_capabilities() & kNumCPUs) >> kNumCPUsShift;
}
#endif /* __ASSEMBLER__ */

#define _COMM_PAGE_BASE_ADDRESS		(0xFFFF4000)	/* outside the normal map bounds */
#define _COMM_PAGE_START_ADDRESS	_COMM_PAGE_BASE_ADDRESS
#define _COMM_PAGE_AREA_LENGTH		(4096)
#define _COMM_PAGE_AREA_USED		(4096)

#define _COMM_PAGE32_BASE_ADDRESS	_COMM_PAGE_BASE_ADDRESS
#define _COMM_PAGE32_AREA_LENGTH	_COMM_PAGE_AREA_LENGTH
#define _COMM_PAGE32_AREA_USED		_COMM_PAGE_AREA_USED
#define _COMM_PAGE32_START_ADDRESS	_COMM_PAGE_START_ADDRESS

/* No Objective-C area in the commpage */
#define _COMM_PAGE32_OBJC_SIZE		0ULL
#define _COMM_PAGE32_OBJC_BASE		0ULL
#define _COMM_PAGE64_OBJC_SIZE		0ULL
#define _COMM_PAGE64_OBJC_BASE		0ULL

/* No 64-bit commpage on ARMv6 */
#define _COMM_PAGE64_BASE_ADDRESS	(-1)
#define _COMM_PAGE64_AREA_LENGTH	(-1)
#define _COMM_PAGE64_AREA_USED		(-1)

/* data in the comm page */
#define _COMM_PAGE_SIGNATURE		(_COMM_PAGE_START_ADDRESS+0x000)	/* first few bytes are a signature */
#define _COMM_PAGE_VERSION		(_COMM_PAGE_START_ADDRESS+0x01E)	/* 16-bit version# */
#define	_COMM_PAGE_THIS_VERSION		1
#define _COMM_PAGE_CPU_CAPABILITIES	(_COMM_PAGE_START_ADDRESS+0x020)	/* uint32_t _cpu_capabilities */
#define _COMM_PAGE_NCPUS		(_COMM_PAGE_START_ADDRESS+0x022)	/* uint8_t number of configured CPUs */
#define _COMM_PAGE_CACHE_LINESIZE	(_COMM_PAGE_START_ADDRESS+0x026)	/* uint16_t cache line size */
#define	_COMM_PAGE_SCHED_GEN		(_COMM_PAGE_START_ADDRESS+0x028)	/* uint32_t scheduler generation number */
#define	_COMM_PAGE_SPIN_COUNT		(_COMM_PAGE_START_ADDRESS+0x02C)	/* uint32_t max spin count for mutexes */
#define _COMM_PAGE_TIMEOFDAY_DATA	(_COMM_PAGE_START_ADDRESS+0x040)	/* gettimeofday() data */

#endif /* _ARM_CPU_CAPABILITIES_H */
#endif /* PRIVATE */
