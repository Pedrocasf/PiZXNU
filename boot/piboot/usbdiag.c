/*
 * USB diagnostics (build/kernel.usbdiag.img, PIBOOT_USB_DIAG): a PiBoot whose
 * load window never closes, for boards with no serial adapter attached.
 *
 * It keeps trying to connect the USB console, with a different set-up every
 * few seconds, and blinks how far the best attempt got, then pauses:
 *   1  the firmware refused to power the USB block
 *   2  the controller did not start (absent, reset timed out, or host mode)
 *   3  connected, but the controller senses no USB voltage
 *   4  voltage sensed, but the host never reset the bus
 *   5  the host reset the bus, but no request arrived
 *   6  requests arrived, but the host did not finish configuring us
 *   solid on: configured; tools/piload can send an image
 */
#include "piboot.h"
#include <pexpert/arm/usbserial.h>

#define TRY_US		7000000u
#define BLINK_US	300000u
#define PAUSE_US	1800000u

/* What each set-up does before usbser_init(); hardware changes persist. */
#define V_PM_ON		1u	/* set PM_USB.CTRLEN */
#define V_PM_CYCLE	2u	/* clear it, then set it */
#define V_MBOX_CYCLE	4u	/* power-cycle through the firmware */

static const struct {
	const char *name;
	uint32_t steps, quirks;
} variants[] = {
	{ "normal", 0, 0 },
	{ "PM_USB on", V_PM_ON, 0 },
	{ "PM_USB off and on", V_PM_CYCLE, 0 },
	{ "no TermSelDLPulse", 0, USBSER_Q_NO_TERMSEL },
	{ "forced session", 0, USBSER_Q_FORCE_SESSION },
	{ "firmware power cycle", V_MBOX_CYCLE, 0 },
	{ "firmware power cycle, PM_USB on", V_MBOX_CYCLE | V_PM_ON, 0 },
};
#define NVARIANTS	(sizeof(variants) / sizeof(variants[0]))

static uint32_t variant, try_start, blink_start;
static unsigned best, blinks;

static uint32_t now_us(void)
{
	return mmio_read(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO);
}

static void reached(unsigned stage)
{
	if (stage > best)
		best = stage;
}

static uint32_t pm_usb(void)
{
	return mmio_read(BCM2835_PM_BASE + PM_USB);
}

static void pm_usb_set(uint32_t v)
{
	mmio_write(BCM2835_PM_BASE + PM_USB, PM_PASSWORD | v);
}

/* The controller as we found it: nothing here changes it. */
static void dump_core(const char *when)
{
	static const uint16_t regs[] = {
		0x000, 0x008, 0x00C, 0x010, 0x014, 0x040, 0x044, 0x048, 0x04C, 0x050,
		0x080, 0x084, 0x088, 0x440, 0x800, 0x804, 0x808, 0xE00
	};
	printf("[usbdiag] registers %s: PM_USB %x\n", when, pm_usb());
	for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
		printf("  %x=%x\n", regs[i], mmio_read(BCM2835_USB_BASE + regs[i]));
}

static void try_variant(void)
{
	uint32_t steps = variants[variant].steps;

	printf("[usbdiag] trying: %s\n", variants[variant].name);
	if (steps & V_MBOX_CYCLE) {
		int off = mbox_power_off(MBOX_POWER_USB);
		uint32_t pm = pm_usb();
		delay_us(100000);
		usb_powered = mbox_power_on(MBOX_POWER_USB) == 0;
		printf("[usbdiag] power off %s (PM_USB %x), on %s (PM_USB %x)\n",
		       off == 0 ? "ok" : "refused", pm, usb_powered ? "ok" : "refused", pm_usb());
	}
	if (steps & V_PM_CYCLE) {
		pm_usb_set(0);
		delay_us(100000);
	}
	if (steps & (V_PM_ON | V_PM_CYCLE)) {
		pm_usb_set(PM_USB_CTRLEN);
		delay_us(100000);
	}
	usb_up = 0;
	reached(usb_powered ? 2 : 1);
	usbser_quirks = variants[variant].quirks;
	/* Try even if the firmware refused: the block may be on already. */
	int err = usbser_init(BCM2835_USB_BASE, BCM2835_SYSTIMER_BASE + SYSTIMER_CLO);
	if (err != 0) {
		printf("[usbdiag] %s\n", usbser_strerror(err));
	} else {
		usb_up = 1;
		reached(3);
	}
	try_start = now_us();
}

static void report(void)
{
	struct usbser_debug d;

	usbser_get_debug(&d);
	printf("[usbdiag] best stage %u; state %u resets %u setups %u suspends %u PM_USB %x\n",
	       best, (unsigned)usbser_state(), d.bus_resets, d.setups, d.suspends, pm_usb());
	printf("[usbdiag] GOTGCTL %x GUSBCFG %x GINTSTS %x\n", d.gotgctl, d.gusbcfg, d.gintsts);
	printf("[usbdiag] DCFG %x DCTL %x DSTS %x\n", d.dcfg, d.dctl, d.dsts);
}

/* Called all the time from the load window. */
static void tick(void)
{
	struct usbser_debug d;
	uint32_t now = now_us();

	if (usb_up) {
		if (usbser_state() >= USBSER_CONFIGURED) {
			if (best != 7) {
				best = 7;
				printf("[usbdiag] connected with: %s\n", variants[variant].name);
				report();
			}
			led_set(1);
			return;
		}
		usbser_get_debug(&d);
		if (d.gotgctl & USBSER_GOTGCTL_BSESVLD && !(usbser_quirks & USBSER_Q_FORCE_SESSION))
			reached(4);
		if (d.bus_resets)
			reached(5);
		if (d.setups)
			reached(6);
	}

	if (now - try_start > TRY_US) {
		report();
		if (usb_up)
			usbser_shutdown(0);
		variant = (variant + 1) % NVARIANTS;
		try_variant();
		now = now_us();
	}

	/* best blinks, then a pause; a stage change shows from the next group. */
	uint32_t t = now - blink_start;
	uint32_t lit = blinks * 2 * BLINK_US;
	if (t >= lit + PAUSE_US) {
		blink_start = now;
		blinks = best > 6 ? 6 : best;
		t = 0;
		lit = blinks * 2 * BLINK_US;
	}
	int on = 0;
	for (unsigned i = 0; i < blinks; i++)
		if (t >= i * 2 * BLINK_US && t < (i * 2 + 1) * BLINK_US)
			on = 1;
	led_set(on);
}

void usb_diag_window(uint32_t staging, uint32_t staging_size, struct loaded_image *out)
{
	dump_core("as the firmware left them");
	try_variant();
	dump_core("after set-up");
	blink_start = now_us();
	loader_tick = tick;
	while (loader_window(0xFFFFFFFFu, staging, staging_size, out) != 0)
		;
	loader_tick = 0;
}
