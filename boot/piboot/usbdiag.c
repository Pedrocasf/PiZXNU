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

#define TRY_US		10000000u
#define BLINK_US	300000u
#define PAUSE_US	1800000u

#define V_VBUS		1u	/* tell the core that the session is valid */
#define V_POWER		2u	/* power-cycle the USB block first */
#define NVARIANTS	4u

static const char *const variant_name[NVARIANTS] = {
	"normal", "forced session", "power cycle", "power cycle + forced session"
};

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

static void try_variant(void)
{
	printf("[usbdiag] trying: %s\n", variant_name[variant]);
	if (variant & V_POWER) {
		int off = mbox_power_off(MBOX_POWER_USB);
		delay_us(100000);
		usb_powered = mbox_power_on(MBOX_POWER_USB) == 0;
		printf("[usbdiag] power off %s, on %s\n", off == 0 ? "ok" : "refused",
		       usb_powered ? "ok" : "refused");
	}
	usb_up = 0;
	reached(usb_powered ? 2 : 1);
	usbser_force_session = (variant & V_VBUS) != 0;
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
	printf("[usbdiag] best stage %u; state %u resets %u setups %u\n", best,
	       (unsigned)usbser_state(), d.bus_resets, d.setups);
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
				printf("[usbdiag] connected with: %s\n", variant_name[variant]);
				report();
			}
			led_set(1);
			return;
		}
		usbser_get_debug(&d);
		if (d.gotgctl & USBSER_GOTGCTL_BSESVLD && !usbser_force_session)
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
	try_variant();
	blink_start = now_us();
	loader_tick = tick;
	while (loader_window(0xFFFFFFFFu, staging, staging_size, out) != 0)
		;
	loader_tick = 0;
}
