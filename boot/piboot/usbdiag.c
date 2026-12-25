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

#define TRY_US		4000000u
#define BLINK_US	300000u
#define PAUSE_US	1800000u

/* What each set-up does before usbser_init(); hardware changes persist. */
#define V_PM_ON		1u	/* set PM_USB.CTRLEN */
#define V_PM_CYCLE	2u	/* clear it, then set it */
#define V_MBOX_CYCLE	4u	/* power-cycle through the firmware */
/* What it does after usbser_init(), while soft-disconnected again. */
#define V_HS		8u	/* DCFG.DevSpd 0: high speed */
#define V_FS48		16u	/* DCFG.DevSpd 3: full speed, 48 MHz serial PHY */
#define V_PHYSEL	32u	/* GUSBCFG.PHYSel: the full-speed serial PHY */
#define V_TESTJ		64u	/* DCTL.TstCtl 1: drive J (D+ high) on the lines */

/* What it writes to the PHY, over MDIO, before usbser_init(). */
#define V_PHY_DEV	128u	/* the device-mode values of registers 15 and 18 */
#define V_PHY_INIT	256u	/* the whole device-mode start-up sequence */

#define V_PHY15		512u	/* only register 15 */
#define V_PHY18		1024u	/* only register 18 */
#define V_CFG		2048u	/* GUSBCFG exactly as the open firmware sets it */
#define V_HOSTPROBE	4096u	/* read the line levels as a host first */

#define R_GUSBCFG	0x00C
#define R_HPRT		0x440
#define R_GMDIOCSR	0x080
#define R_GMDIOGEN	0x084
#define R_GVBUSDRV	0x088
#define R_GINTSTS	0x014
#define R_DCFG		0x800
#define R_DCTL		0x804
#define R_DSTS		0x808

static const struct {
	const char *name;
	uint32_t steps, quirks;
} variants[] = {
	{ "normal", 0, 0 },
	{ "line levels as a host", V_HOSTPROBE, 0 },
	{ "test mode J", V_TESTJ, 0 },
	{ "PHY device init, high speed, exact GUSBCFG", V_PHY_INIT | V_HS | V_CFG, 0 },
	{ "power cycle, PHY 15 only", V_MBOX_CYCLE | V_PHY15, 0 },
	{ "power cycle, PHY 18 only", V_MBOX_CYCLE | V_PHY18, 0 },
	{ "power cycle, PHY device init, high speed", V_MBOX_CYCLE | V_PHY_INIT | V_HS, 0 },
	{ "power cycle, test mode J", V_MBOX_CYCLE | V_TESTJ, 0 },
	{ "test mode J, PHY device mode", V_PHY_DEV | V_TESTJ, 0 },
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

static uint32_t core(uint32_t reg)
{
	return mmio_read(BCM2835_USB_BASE + reg);
}

static void core_set(uint32_t reg, uint32_t v)
{
	mmio_write(BCM2835_USB_BASE + reg, v);
}

/*
 * The USB PHY's own registers, over the controller's MDIO port. The access
 * method and the device-mode values are those of librerpi's open firmware
 * (rpi-open-firmware, BCM2708UsbPhy.cc); Broadcom does not document them.
 */
static void mdio_wait(void)
{
	uint32_t start = now_us();
	while ((core(R_GMDIOCSR) & (1u << 31)) && now_us() - start < 10000)
		;
}

static void mdio(uint32_t op, uint32_t reg, uint32_t value)
{
	core_set(R_GMDIOGEN, 0xFFFFFFFFu);	/* preamble */
	mdio_wait();
	core_set(R_GMDIOGEN, op | ((reg & 0x1F) << 18) | value);
	mdio_wait();
	core_set(R_GMDIOGEN, 0);
	mdio_wait();
}

static uint32_t phy_read(uint32_t reg)
{
	mdio(0x60020000u, reg, 0);
	return core(R_GMDIOCSR) & 0xFFFF;
}

static void phy_write(uint32_t reg, uint32_t value)
{
	mdio(0x50020000u, reg, value);
}

static void phy_dump(const char *when)
{
	printf("[usbdiag] PHY %s (GMDIOCSR %x):", when, core(R_GMDIOCSR));
	for (uint32_t i = 0; i < 32; i++) {
		uint32_t v = phy_read(i);
		if (v)
			printf(" %x=%x", i, v);
	}
	printf("\n");
}

static void phy_setup(uint32_t steps)
{
	if (steps & V_PHY_INIT) {
		core_set(R_GMDIOCSR, 1u << 18);
		delay_us(1000);
		phy_write(0x15, 0x1111);
		phy_write(0x19, 0x0004);
		phy_write(0x18, 0x0342);
		phy_write(0x1D, 0x0004);
		phy_write(0x17, 0x1632);		/* for the 19.2 MHz crystal */
		for (int tries = 20; tries && (phy_read(0x1B) & (1u << 7)); tries--)
			delay_us(100);
		core_set(R_GVBUSDRV, core(R_GVBUSDRV) & ~(1u << 7));
		phy_write(0x1E, 0x8000);
		phy_write(0x1D, 0x5000);
		phy_write(0x19, 0xC004);
		phy_write(0x20, 0x1C2F);
		phy_write(0x22, 0x0100);
		phy_write(0x24, 0x0010);
		phy_write(0x19, 0x0004);
		delay_us(1000);
	}
	if (steps & V_PHY_DEV) {
		phy_write(0x15, 0x1111);
		phy_write(0x18, 0x0342);
		delay_us(1000);
	}
	if (steps & V_PHY15)
		phy_write(0x15, 0x1111);
	if (steps & V_PHY18)
		phy_write(0x18, 0x0342);
	if (steps & (V_PHY_INIT | V_PHY_DEV | V_PHY15 | V_PHY18))
		phy_dump("changed");
}

/* HPRT bits 10 and 11 are the D+ and D- levels, but only in host mode. */
static void host_probe(void)
{
	core_set(R_GUSBCFG, (core(R_GUSBCFG) & ~(1u << 30)) | (1u << 29));
	delay_us(50000);
	printf("  host mode: GINTSTS %x HPRT %x", core(R_GINTSTS), core(R_HPRT));
	core_set(R_HPRT, 1u << 12);			/* port power */
	delay_us(150000);
	printf(", powered %x", core(R_HPRT));
	core_set(R_HPRT, (1u << 12) | (1u << 13));	/* test J */
	delay_us(20000);
	printf(", test J %x", core(R_HPRT));
	core_set(R_HPRT, (1u << 12) | (2u << 13));	/* test K */
	delay_us(20000);
	printf(", test K %x\n", core(R_HPRT));
	core_set(R_HPRT, 0);
}

/* Disconnects, changes the set-up, reconnects, and logs what the bus does. */
static void reconnect(uint32_t steps)
{
	core_set(R_DCTL, core(R_DCTL) | 2);		/* SftDiscon */
	delay_us(100000);
	if (steps & V_PHYSEL) {
		core_set(R_GUSBCFG, core(R_GUSBCFG) | (1u << 6));
		delay_us(10000);
	}
	if (steps & V_CFG) {
		core_set(R_GUSBCFG, 0x40402700);
		delay_us(30000);
	}
	if (steps & V_HS)
		core_set(R_DCFG, core(R_DCFG) & ~3u);
	if (steps & V_FS48)
		core_set(R_DCFG, core(R_DCFG) | 3u);
	core_set(R_GINTSTS, 0xFFFFFFFFu);
	core_set(R_DCTL, (core(R_DCTL) & ~2u) | (steps & V_TESTJ ? 1u << 4 : 0));

	uint32_t start = now_us(), gint = ~0u, dsts = ~0u;
	unsigned lines = 0;
	while (now_us() - start < 400000 && lines < 10) {
		uint32_t g = core(R_GINTSTS) & ~8u;	/* not the SOF bit */
		uint32_t d = core(R_DSTS) & 0xFFu;	/* not the frame number */
		if (g == gint && d == dsts)
			continue;
		printf("  +%u us: GINTSTS %x DSTS %x\n", now_us() - start, g, d);
		gint = g;
		dsts = d;
		lines++;
	}
	printf("  DCFG %x DCTL %x GUSBCFG %x GMDIOCSR %x GVBUSDRV %x\n", core(R_DCFG),
	       core(R_DCTL), core(R_GUSBCFG), core(0x080), core(0x088));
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
	if (steps & V_MBOX_CYCLE)
		phy_dump("after the power cycle");
	/* A core reset does not undo an earlier PHYSel, HNP or SRP. */
	core_set(R_GUSBCFG, core(R_GUSBCFG) & ~((1u << 6) | (3u << 8)));
	phy_setup(steps);
	if (steps & V_HOSTPROBE)
		host_probe();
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
		if (steps)		/* its logging delays the first replies */
			reconnect(steps);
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
	phy_dump("as the firmware left it");
	printf("[usbdiag] CM_TDCLKEN %x CM_PERIICTL %x CM_PERIIDIV %x PM_IMAGE %x\n",
	       mmio_read(BCM2835_PERIPH_BASE + 0x101144), mmio_read(BCM2835_PERIPH_BASE + 0x101020),
	       mmio_read(BCM2835_PERIPH_BASE + 0x101024), mmio_read(BCM2835_PERIPH_BASE + 0x100108));
	try_variant();
	dump_core("after set-up");
	blink_start = now_us();
	loader_tick = tick;
	while (loader_window(0xFFFFFFFFu, staging, staging_size, out) != 0)
		;
	loader_tick = 0;
}
