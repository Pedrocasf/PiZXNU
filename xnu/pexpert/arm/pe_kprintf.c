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
 * PiZXNU: kprintf and the console output hook for the ARM platform expert.
 *
 * One core, so kprintf only masks interrupts around the whole call; the
 * simple lock the Intel/PPC ports use would also need a valid current_thread,
 * and kprintf is called before thread_bootstrap() sets one. Output stays on
 * during bring-up (disable_serial_output = FALSE) so the console sees the
 * kernel's progress.
 */

#include <stdarg.h>
#include <pexpert/pexpert.h>
#include <pexpert/protos.h>
#include <machine/machine_routines.h>

void (*PE_kputc)(char c);
unsigned int disable_serial_output = FALSE;

void
PE_init_kprintf(boolean_t vm_initialized)
{
	(void)vm_initialized;
	PE_kputc = cnputc;
	disable_serial_output = FALSE;
}

#undef kprintf

void
kprintf(const char *fmt, ...)
{
	va_list listp;
	boolean_t state;

	if (disable_serial_output)
		return;

	state = ml_set_interrupts_enabled(FALSE);
	va_start(listp, fmt);
	_doprnt(fmt, &listp, PE_kputc ? PE_kputc : cnputc, 16);
	va_end(listp);
	ml_set_interrupts_enabled(state);
}
