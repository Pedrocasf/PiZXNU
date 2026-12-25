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
 * PiZXNU: stop the kernel but keep its consoles alive.
 *
 * The USB serial console is polled, and the running kernel only polls it
 * while printing, so a message printed just before a halt never reaches a
 * USB-only host. This polls it forever: it reconnects to the host, repeats
 * the message each time the port is opened, shows the outcome on the ACT
 * LED, and lets tools/piload reset the board. It takes no locks and needs
 * no interrupts or scheduler, so panic() can end here.
 *
 *   ACT LED   ok: a short blink once a second; failed: 5 Hz
 */

#include <stdint.h>
#include <mach/boolean.h>
#include <pexpert/arm/bcm2835.h>
#include <pexpert/arm/usbserial.h>
#include <arm/early_io.h>
#include <arm/machine_routines.h>

extern void	arm_console_hold(boolean_t ok, const char *msg) __attribute__((noreturn));
extern void	cnputc(char c);
extern int	cngetc(void);
extern void	pe_arm_led_set(int on);
extern uint32_t	pe_arm_now_us(void);
extern void	pe_arm_reset(void) __attribute__((noreturn));

static void
hold_puts(const char *s)
{
	for (; *s; s++) {
		if (*s == '\n')
			cnputc('\r');
		cnputc(*s);
	}
}

void
arm_console_hold(boolean_t ok, const char *msg)
{
	static const char reset_magic[] = PIZXNU_RESET_MAGIC;
	unsigned int match = 0;
	enum usbser_state last;
	uint32_t opened_at, start;
	boolean_t repeat = FALSE;

	(void)ml_set_interrupts_enabled(FALSE);

	/*
	 * A short run can end while the host is still opening the port, and
	 * unplugging then would lose the log it is about to read. Only if it
	 * reads nothing for a while has it given up on us, as nobody polled:
	 * replug, which keeps the unread output.
	 */
	start = pe_arm_now_us();
	while (usbser_state() != USBSER_OFF && pe_arm_now_us() - start < 4000000) {
		usbser_poll();
		if (usbser_state() == USBSER_OPEN && usbser_pending() == 0 &&
		    pe_arm_now_us() - start > 300000) {
			repeat = TRUE;
			break;
		}
	}
	if (!repeat) {
		usbser_shutdown(0);
		(void)usbser_init(ARM_EARLY_IO_P2V(BCM2835_USB_BASE),
		    ARM_EARLY_IO_P2V(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO));
	}
	last = usbser_state();
	opened_at = pe_arm_now_us();
	hold_puts("[hold] kernel stopped; send a new one with tools/piload\n");

	for (;;) {
		enum usbser_state st;
		uint32_t now;
		int c;

		usbser_poll();
		now = pe_arm_now_us();
		st = usbser_state();
		if (st != last) {
			if (st == USBSER_OPEN) {
				opened_at = now;
				repeat = TRUE;
			}
			last = st;
		}
		/*
		 * Repeat the message once the backlog is out: if the backlog
		 * filled the buffer, the original was dropped.
		 */
		if (repeat && now - opened_at > 500000 && usbser_pending() == 0) {
			repeat = FALSE;
			hold_puts("\n[hold] ");
			hold_puts(msg);
			hold_puts("\n");
		}

		c = cngetc();
		if (c >= 0) {
			match = (c == reset_magic[match]) ? match + 1 :
			    (c == reset_magic[0]);
			if (match == sizeof(reset_magic) - 1) {
				hold_puts("\n[piload] reset requested, rebooting into PiBoot\n");
				usbser_shutdown(200000);
				pe_arm_reset();
			}
		}

		/* now wraps every 71 minutes; the LED may skip a beat then. */
		pe_arm_led_set(ok ? (now % 1000000 < 100000) : (now % 200000 < 100000));
	}
}
