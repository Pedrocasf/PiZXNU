/*
 * Copyright (c) 2000 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: machine-dependent pieces of the BSD kernel.
 *
 * grade_binary() says which Mach-O CPU types this kernel can run: armv6
 * only. 64-bit ARM binaries are not executable here.
 */

#include <sys/types.h>
#include <mach/machine.h>

extern void md_prepare_for_shutdown(int, int, char *);

int
grade_binary(cpu_type_t exectype, cpu_subtype_t execsubtype)
{
	if (exectype == CPU_TYPE_ARM &&
	    (execsubtype == CPU_SUBTYPE_ARM_V6 ||
	     execsubtype == CPU_SUBTYPE_ARM_ALL))
		return 1;
	return 0;
}

void
md_prepare_for_shutdown(int paniced, int howto, char *command)
{
	(void)paniced;
	(void)howto;
	(void)command;
}
