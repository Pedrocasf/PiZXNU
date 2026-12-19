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
 * PiZXNU: stand-ins for the pieces of the graphics console and panic UI the
 * shared code links against. This tree has no framebuffer driver or video
 * console yet (phase 6); the serial console is the only output.
 */

#include <mach/boolean.h>
#include <pexpert/pexpert.h>

int	vc_progress_meter_enable;
int	vc_progress_meter_value;

void	vcattach(void);
void	vc_enable_progressmeter(int new_value);
void	vc_set_progressmeter(int new_value);
void	vc_progress_set(boolean_t enable, uint32_t vc_delay);
void	panic_dialog_test(void);
int	panic_dialog_set_image(const unsigned char *ptr, unsigned int size);
void	panic_dialog_get_image(unsigned char **ptr, unsigned int *size);

void
vcattach(void)
{
	/* PE_putc is already cnputc from PE_init_printf(FALSE). */
}

void
vc_enable_progressmeter(int new_value)
{
	vc_progress_meter_enable = new_value;
}

void
vc_set_progressmeter(int new_value)
{
	vc_progress_meter_value = new_value;
}

void
vc_progress_set(boolean_t enable, uint32_t vc_delay)
{
	(void)enable;
	(void)vc_delay;
}

/* ---- panic dialog (no graphics console) ---- */

void
panic_dialog_test(void)
{
}

int
panic_dialog_set_image(const unsigned char *ptr, unsigned int size)
{
	(void)ptr;
	(void)size;
	return 1;			/* not supported */
}

void
panic_dialog_get_image(unsigned char **ptr, unsigned int *size)
{
	*ptr = (unsigned char *)0;
	*size = 0;
}
