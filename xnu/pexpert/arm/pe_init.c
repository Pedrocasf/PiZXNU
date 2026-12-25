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
 * PiZXNU: the minimal ARM platform expert for the BCM2835.
 *
 * It records what PiBoot handed over (boot_args, device tree, video), and
 * provides the console hooks IOKit and BSD use. IOKit's platform driver for
 * the BCM2835 device tree (and the real interrupt-controller binding) comes
 * in phase 4.
 */

#include <mach/machine.h>
#include <pexpert/pexpert.h>
#include <pexpert/boot.h>
#include <pexpert/device_tree.h>
#include <kern/debug.h>
#include <kern/sched_prim.h>
#include <machine/machine_routines.h>
#include <vm/pmap.h>

PE_state_t PE_state;

extern void pe_arm_mbox_init(void);

/* Defined by rtclock.c (the BCM2835 system timer is the timebase). */

void
PE_init_platform(boolean_t vm_initialized, void *args)
{
	boot_args *ba = (boot_args *)args;

	if (!PE_state.initialized) {
		PE_state.initialized = TRUE;
		PE_state.bootArgs = args;
		PE_state.deviceTreeHead = ba->deviceTreeP;
		PE_state.video.v_baseAddr = ba->Video.v_baseAddr;
		PE_state.video.v_rowBytes = ba->Video.v_rowBytes;
		PE_state.video.v_width = ba->Video.v_width;
		PE_state.video.v_height = ba->Video.v_height;
		PE_state.video.v_depth = ba->Video.v_depth;
		PE_state.video.v_display = ba->Video.v_display;
		{
			static const char fmt[9] = "PPPPPPPP";
			int i;

			for (i = 0; i < 8; i++)
				PE_state.video.v_pixelFormat[i] = fmt[i];
			PE_state.video.v_pixelFormat[8] = '\0';
		}
	}

	if (!vm_initialized) {
		pe_arm_mbox_init();
		if (PE_state.deviceTreeHead != NULL)
			DTInit(PE_state.deviceTreeHead);
	}
}

int
PE_current_console(PE_Video *info)
{
	if (info != NULL)
		*info = PE_state.video;
	return 0;
}

int
PE_initialize_console(PE_Video *info, int op)
{
	(void)op;
	if (info != NULL) {
		info->v_offset = 0;
		info->v_length = 0;
		info->v_display = 0;
	}
	return 0;
}

void
PE_create_console(void)
{
}

void
PE_display_icon(unsigned int flags, const char *name)
{
	(void)flags;
	(void)name;
}

void
PE_init_iokit(void)
{
	PE_init_kprintf(TRUE);
	PE_init_printf(TRUE);
	/*
	 * Starts IOKit and, through OSlibkernInit(), runs the kernel's C++
	 * constructors (including the KLDBootstrap one, which initializes
	 * OSKext). The BCM2835 platform driver that matches our device tree
	 * is still to come; until then StartIOKit creates the generic
	 * platform root.
	 */
	StartIOKit(PE_state.deviceTreeHead, PE_state.bootArgs, NULL, NULL);
}

static timebase_callback_func gTimebaseCallback;

void
PE_register_timebase_callback(timebase_callback_func callback)
{
	gTimebaseCallback = callback;
	PE_call_timebase_callback();
}

void
PE_call_timebase_callback(void)
{
	struct timebase_freq_t freq;

	/* 1 MHz system timer: one tick is one microsecond. */
	freq.timebase_num = 1;
	freq.timebase_den = 1;
	if (gTimebaseCallback != NULL)
		gTimebaseCallback(&freq);
}

boolean_t
PE_get_hotkey(unsigned char key)
{
	(void)key;
	return FALSE;
}

void
PE_install_interrupt_handler(void *nub, int source, void *target,
    IOInterruptHandler handler, void *refCon)
{
	ml_install_interrupt_handler(nub, source, target, handler, refCon);
}
