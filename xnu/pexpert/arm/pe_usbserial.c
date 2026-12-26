/*
 * PiZXNU: polled USB serial console for the BCM2835's Synopsys DesignWare
 * USB 2.0 OTG controller ("DWC2", core 2.80a), in device mode.
 *
 * Presents one CDC-ACM function (an interrupt notification endpoint plus a
 * bulk IN/OUT pair) inside an interface association, so Windows 10+ binds
 * its inbox usbser.sys, and Linux and macOS their cdc-acm drivers. Runs at
 * full speed (12 Mbit/s): 64-byte bulk packets, which is plenty for a
 * console. The controller is used in slave (FIFO, no DMA) mode, so there
 * are no cache-coherency concerns, and everything is polled. The kernel can
 * have an interrupt say when to poll (usbser_enable_interrupts()).
 *
 * Endpoints: EP0 control, EP1 OUT bulk (host -> Pi), EP1 IN bulk (Pi ->
 * host), EP2 IN interrupt (CDC notifications; never sent).
 *
 * USB IDs: 1209:0001 is pid.codes' test PID, free to use for testing.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#include <stdint.h>
#include <pexpert/arm/usbserial.h>

/* ---- DWC2 registers (offsets from the controller base) ---- */
#define GOTGCTL		0x000
#define GAHBCFG		0x008
#define GUSBCFG		0x00C
#define GRSTCTL		0x010
#define GINTSTS		0x014
#define GINTMSK		0x018
#define GRXSTSP		0x020
#define GRXFSIZ		0x024
#define GNPTXFSIZ	0x028
#define GNPTXSTS	0x02C
#define GSNPSID		0x040
#define GHWCFG4		0x050
#define GMDIOCSR	0x080	/* BCM2835: MDIO port to the USB PHY */
#define GMDIOGEN	0x084
#define DIEPTXF(n)	(0x100 + 4 * (n))	/* n >= 1 */
#define DCFG		0x800
#define DCTL		0x804
#define DSTS		0x808
#define DIEPMSK		0x810
#define DOEPMSK		0x814
#define DAINTMSK	0x81C
#define DIEPCTL(n)	(0x900 + 0x20 * (n))
#define DIEPINT(n)	(0x908 + 0x20 * (n))
#define DIEPTSIZ(n)	(0x910 + 0x20 * (n))
#define DTXFSTS(n)	(0x918 + 0x20 * (n))
#define DOEPCTL(n)	(0xB00 + 0x20 * (n))
#define DOEPINT(n)	(0xB08 + 0x20 * (n))
#define DOEPTSIZ(n)	(0xB10 + 0x20 * (n))
#define PCGCCTL		0xE00
#define DFIFO(n)	(0x1000 * ((n) + 1))

#define GOTGCTL_BVALOEN		(1u << 6)
#define GOTGCTL_BVALOVAL	(1u << 7)
#define GUSBCFG_PHYIF16		(1u << 3)
#define GUSBCFG_TRDT_MASK	(0xFu << 10)
#define GUSBCFG_TRDT(x)		((uint32_t)(x) << 10)
#define GUSBCFG_TERMSELDLPULSE	(1u << 22)
#define GUSBCFG_FORCEHOST	(1u << 29)
#define GUSBCFG_FORCEDEV	(1u << 30)
#define GAHBCFG_GLBLINTRMSK	(1u << 0)
#define GAHBCFG_NPTXFEMPLVL	(1u << 7)
#define GRSTCTL_CSFTRST		(1u << 0)
#define GRSTCTL_RXFFLSH		(1u << 4)
#define GRSTCTL_TXFFLSH		(1u << 5)
#define GRSTCTL_TXFNUM_ALL	(0x10u << 6)
#define GRSTCTL_AHBIDLE		(1u << 31)
#define GINTSTS_CURMOD_HOST	(1u << 0)
#define GINTSTS_RXFLVL		(1u << 4)
#define GINTSTS_USBSUSP		(1u << 11)
#define GINTSTS_USBRST		(1u << 12)
#define GINTSTS_ENUMDONE	(1u << 13)
#define GINTSTS_IEPINT		(1u << 18)
#define DIEPMSK_XFERCOMPL	(1u << 0)
#define GHWCFG4_DEDFIFO		(1u << 25)
#define DCFG_DEVSPD_FS		(1u << 0)	/* full speed on the UTMI+ (HS) PHY */
#define DCFG_DEVADDR_MASK	(0x7Fu << 4)
#define DCFG_DEVADDR(a)		((uint32_t)(a) << 4)
#define DCTL_SFTDISCON		(1u << 1)
#define DCTL_CGNPINNAK		(1u << 8)
#define DCTL_CGOUTNAK		(1u << 10)
#define EPCTL_MPS_MASK		0x7FFu
#define EPCTL_USBACTEP		(1u << 15)
#define EPCTL_TYPE_BULK		(2u << 18)
#define EPCTL_TYPE_INTR		(3u << 18)
#define EPCTL_STALL		(1u << 21)
#define EPCTL_TXFNUM(n)		((uint32_t)(n) << 22)
#define EPCTL_CNAK		(1u << 26)
#define EPCTL_SNAK		(1u << 27)
#define EPCTL_SETD0PID		(1u << 28)
#define EPCTL_EPDIS		(1u << 30)
#define EPCTL_EPENA		(1u << 31)
#define TSIZ_PKTCNT(n)		((uint32_t)(n) << 19)
#define DOEPTSIZ0_SUPCNT(n)	((uint32_t)(n) << 29)
#define GRXSTS_EPNUM(x)		((x) & 0xF)
#define GRXSTS_BCNT(x)		(((x) >> 4) & 0x7FF)
#define GRXSTS_PKTSTS(x)	(((x) >> 17) & 0xF)
#define PKTSTS_OUT_DATA		2
#define PKTSTS_OUT_DONE		3
#define PKTSTS_SETUP_DONE	4
#define PKTSTS_SETUP_DATA	6

/* FIFO RAM layout, in 32-bit words. */
#define RXFIFO_WORDS	256
#define TXFIFO0_WORDS	64	/* EP0 IN (shared mode: all non-periodic IN) */
#define TXFIFO1_WORDS	128	/* EP1 IN bulk */
#define TXFIFO2_WORDS	16	/* EP2 IN interrupt */

#define EP0_MPS		64
#define BULK_MPS	64
/*
 * Bulk IN packets carry at most 63 bytes. A full-sized packet doesn't end a
 * transfer for a host reading into a larger buffer, so the tail of a burst
 * could sit undelivered until more output came; short packets always end it.
 * One packet is one transfer: transfers of several stalled on a Pi Zero v1.3.
 */
#define BULK_TX_CHUNK	(BULK_MPS - 1)
/* An OUT transfer: whole packets, that fit the RX FIFO with others. */
#define BULK_RX_PACKETS	8

/* ---- USB descriptors ---- */
#define USB_VID		0x1209
#define USB_PID		0x0001

static const uint8_t dev_desc[18] = {
	18, 1,			/* bLength, DEVICE */
	0x00, 0x02,		/* bcdUSB 2.00 */
	0xEF, 0x02, 0x01,	/* class: miscellaneous, IAD */
	EP0_MPS,
	USB_VID & 0xFF, USB_VID >> 8,
	USB_PID & 0xFF, USB_PID >> 8,
	0x00, 0x01,		/* bcdDevice 1.00 */
	1, 2, 3,		/* manufacturer, product, serial strings */
	1			/* one configuration */
};

#define CONFIG_TOTAL	75
static const uint8_t config_desc[CONFIG_TOTAL] = {
	/* configuration */
	9, 2, CONFIG_TOTAL, 0, 2, 1, 0, 0x80, 250,	/* 2 interfaces, bus powered, 500 mA */
	/* interface association: interfaces 0-1 are one CDC-ACM function */
	8, 11, 0, 2, 0x02, 0x02, 0x01, 0,
	/* interface 0: CDC communication, ACM, one endpoint */
	9, 4, 0, 0, 1, 0x02, 0x02, 0x01, 0,
	5, 0x24, 0x00, 0x10, 0x01,	/* CDC header 1.10 */
	5, 0x24, 0x01, 0x00, 0x01,	/* call management: data on interface 1 */
	4, 0x24, 0x02, 0x02,		/* ACM: line coding and serial state */
	5, 0x24, 0x06, 0x00, 0x01,	/* union: control 0, data 1 */
	7, 5, 0x82, 0x03, 8, 0, 16,	/* EP2 IN interrupt, 8 bytes, 16 ms */
	/* interface 1: CDC data, two endpoints */
	9, 4, 1, 0, 2, 0x0A, 0x00, 0x00, 0,
	7, 5, 0x01, 0x02, BULK_MPS, 0, 0,	/* EP1 OUT bulk */
	7, 5, 0x81, 0x02, BULK_MPS, 0, 0,	/* EP1 IN bulk */
};

static const char *const strings[] = { 0, "PiZXNU", "PiZXNU console", "0001" };

/* ---- State ---- */
#define TX_RING		65536	/* power of two */
#define RX_RING		16384	/* power of two */

static struct {
	uintptr_t base;
	volatile uint32_t *clo;
	enum usbser_state state;
	int dedicated_fifos;
	uint8_t setup[8];
	int ctrl_out_pending;	/* expecting a control OUT data stage (SET_LINE_CODING) */
	uint8_t line_coding[7];
	uint8_t ep0_buf[128];
	uint8_t tx[TX_RING];
	uint32_t tx_head, tx_tail;	/* free-running; index with & (TX_RING - 1) */
	uint8_t rx[RX_RING];
	uint32_t rx_head, rx_tail;
	/*
	 * EP1 OUT is only re-armed while the RX ring has room for a whole
	 * transfer; until then the host gets NAKs and retries. That makes the
	 * host -> Pi direction lossless (the kernel loader relies on it).
	 */
	int ep1_out_paused;
	uint32_t bus_resets, setups, suspends;	/* for usbser_get_debug() */
} us;

uint32_t usbser_quirks;

/* BCM2835 peripheral reads can be reordered across peripherals: fence them. */
static inline void
dmb(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 5" :: "r"(0) : "memory");
}

static inline uint32_t
rd(uint32_t off)
{
	return *(volatile uint32_t *)(us.base + off);
}

static inline void
wr(uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(us.base + off) = v;
}

static uint32_t
now_us(void)
{
	dmb();
	uint32_t t = *us.clo;
	dmb();
	return t;
}

static void
delay_us(uint32_t n)
{
	uint32_t start = now_us();
	while (now_us() - start < n)
		;
}

/* Waits until (reg & mask) == want, for up to timeout microseconds. */
static int
wait_reg(uint32_t off, uint32_t mask, uint32_t want, uint32_t timeout)
{
	uint32_t start = now_us();
	for (;;) {
		dmb();
		if ((rd(off) & mask) == want)
			return 0;
		if (now_us() - start > timeout)
			return -1;
	}
}

/*
 * Writes a register of the BCM2835's USB PHY over MDIO. Broadcom does not
 * document the PHY; the access method is that of librerpi's open firmware
 * (rpi-open-firmware, BCM2708UsbPhy.cc).
 */
#define GMDIOCSR_BUSY		(1u << 31)
#define GMDIOGEN_WRITE(r, v)	(0x50020000u | ((uint32_t)(r) << 18) | (v))

static void
phy_write(uint32_t reg, uint32_t value)
{
	wr(GMDIOGEN, 0xFFFFFFFFu);		/* preamble */
	wait_reg(GMDIOCSR, GMDIOCSR_BUSY, 0, 10000);
	wr(GMDIOGEN, GMDIOGEN_WRITE(reg, value));
	wait_reg(GMDIOCSR, GMDIOCSR_BUSY, 0, 10000);
	wr(GMDIOGEN, 0);
	wait_reg(GMDIOCSR, GMDIOCSR_BUSY, 0, 10000);
}

static void
flush_fifos(void)
{
	wr(GRSTCTL, GRSTCTL_TXFFLSH | GRSTCTL_TXFNUM_ALL);
	wait_reg(GRSTCTL, GRSTCTL_TXFFLSH, 0, 10000);
	wr(GRSTCTL, GRSTCTL_RXFFLSH);
	wait_reg(GRSTCTL, GRSTCTL_RXFFLSH, 0, 10000);
}

static uint32_t
tx_fifo_space_words(int ep)
{
	if (us.dedicated_fifos)
		return rd(DTXFSTS(ep)) & 0xFFFF;
	return rd(GNPTXSTS) & 0xFFFF;
}

static void
fifo_write(int ep, const uint8_t *p, uint32_t len)
{
	for (uint32_t i = 0; i < len; i += 4) {
		uint32_t w = 0;
		for (uint32_t b = 0; b < 4 && i + b < len; b++)
			w |= (uint32_t)p[i + b] << (8 * b);
		wr(DFIFO(ep), w);
	}
}

/* Reads a received packet from the RX FIFO; bytes past cap are discarded. */
static void
fifo_read(uint8_t *p, uint32_t len, uint32_t cap)
{
	for (uint32_t i = 0; i < len; i += 4) {
		uint32_t w = rd(DFIFO(0));
		for (uint32_t b = 0; b < 4 && i + b < len; b++)
			if (i + b < cap)
				p[i + b] = (uint8_t)(w >> (8 * b));
	}
}

/* ---- Endpoint 0 ---- */

static void
ep0_arm_out(void)
{
	wr(DOEPTSIZ(0), DOEPTSIZ0_SUPCNT(3) | TSIZ_PKTCNT(1) | (3 * 8));
	wr(DOEPCTL(0), rd(DOEPCTL(0)) | EPCTL_EPENA | EPCTL_CNAK);
}

/* Sends len bytes (0 for a status-stage ZLP) as the IN stage of a control transfer. */
static void
ep0_send(const uint8_t *p, uint32_t len, uint32_t wlength)
{
	if (len > wlength)
		len = wlength;
	if (len > sizeof(us.ep0_buf))
		len = sizeof(us.ep0_buf);
	uint32_t pkts = len ? (len + EP0_MPS - 1) / EP0_MPS : 1;
	/* A short host buffer is ended by a short packet; add a ZLP if ours was full-sized. */
	if (len && len < wlength && (len % EP0_MPS) == 0)
		pkts++;
	wr(DIEPTSIZ(0), TSIZ_PKTCNT(pkts) | len);
	wr(DIEPCTL(0), (rd(DIEPCTL(0)) & ~EPCTL_STALL) | EPCTL_EPENA | EPCTL_CNAK);
	if (len)
		fifo_write(0, p, len);
}

static void
ep0_stall(void)
{
	wr(DIEPCTL(0), rd(DIEPCTL(0)) | EPCTL_STALL);
	wr(DOEPCTL(0), rd(DOEPCTL(0)) | EPCTL_STALL);
}

static uint32_t
string_desc(uint8_t index, uint8_t *out)
{
	if (index == 0) {
		out[0] = 4; out[1] = 3; out[2] = 0x09; out[3] = 0x04;	/* English (US) */
		return 4;
	}
	if (index >= sizeof(strings) / sizeof(strings[0]))
		return 0;
	const char *s = strings[index];
	uint32_t n = 2;
	for (; *s && n + 2 <= sizeof(us.ep0_buf); s++) {
		out[n++] = (uint8_t)*s;		/* ASCII as UTF-16LE */
		out[n++] = 0;
	}
	out[0] = (uint8_t)n;
	out[1] = 3;
	return n;
}

static void
ep1_out_arm(void)
{
	if (RX_RING - (us.rx_head - us.rx_tail) <
	    BULK_RX_PACKETS * BULK_MPS) {
		us.ep1_out_paused = 1;
		return;
	}
	us.ep1_out_paused = 0;
	wr(DOEPTSIZ(1), TSIZ_PKTCNT(BULK_RX_PACKETS) |
	    (BULK_RX_PACKETS * BULK_MPS));
	wr(DOEPCTL(1), rd(DOEPCTL(1)) | EPCTL_EPENA | EPCTL_CNAK);
}

static void
activate_endpoints(void)
{
	uint32_t txf1 = us.dedicated_fifos ? 1 : 0;	/* shared mode: non-periodic FIFO */
	uint32_t txf2 = us.dedicated_fifos ? 2 : 1;	/* shared mode: periodic FIFO 1 */

	wr(DIEPCTL(1), BULK_MPS | EPCTL_USBACTEP | EPCTL_TYPE_BULK | EPCTL_TXFNUM(txf1) |
	    EPCTL_SETD0PID | EPCTL_SNAK);
	wr(DIEPCTL(2), 8 | EPCTL_USBACTEP | EPCTL_TYPE_INTR | EPCTL_TXFNUM(txf2) |
	    EPCTL_SETD0PID | EPCTL_SNAK);
	wr(DOEPCTL(1), BULK_MPS | EPCTL_USBACTEP | EPCTL_TYPE_BULK | EPCTL_SETD0PID);
	ep1_out_arm();
}

static void
deactivate_endpoints(void)
{
	for (int ep = 1; ep <= 2; ep++) {
		if (rd(DIEPCTL(ep)) & EPCTL_EPENA)
			wr(DIEPCTL(ep), rd(DIEPCTL(ep)) | EPCTL_EPDIS | EPCTL_SNAK);
		wr(DIEPCTL(ep), 0);
		wr(DIEPINT(ep), 0xFF);
	}
	if (rd(DOEPCTL(1)) & EPCTL_EPENA)
		wr(DOEPCTL(1), rd(DOEPCTL(1)) | EPCTL_EPDIS | EPCTL_SNAK);
	wr(DOEPCTL(1), 0);
	wr(DOEPINT(1), 0xFF);
}

static void
handle_setup(void)
{
	uint8_t bmRequestType = us.setup[0], bRequest = us.setup[1];
	uint16_t wValue = (uint16_t)(us.setup[2] | (us.setup[3] << 8));
	uint16_t wLength = (uint16_t)(us.setup[6] | (us.setup[7] << 8));
	uint8_t type = (bmRequestType >> 5) & 3;	/* 0 standard, 1 class */

	us.ctrl_out_pending = 0;

	if (type == 0) {
		switch (bRequest) {
		case 6: {	/* GET_DESCRIPTOR */
			uint8_t dtype = wValue >> 8, index = wValue & 0xFF;
			if (dtype == 1) {
				ep0_send(dev_desc, sizeof(dev_desc), wLength);
			} else if (dtype == 2) {
				ep0_send(config_desc, sizeof(config_desc), wLength);
			} else if (dtype == 3) {
				uint32_t n = string_desc(index, us.ep0_buf);
				if (n)
					ep0_send(us.ep0_buf, n, wLength);
				else
					ep0_stall();
			} else {
				/* Device qualifier etc.: a full-speed-only device stalls these. */
				ep0_stall();
			}
			return;
		}
		case 5:		/* SET_ADDRESS: the core applies it after the status stage */
			wr(DCFG, (rd(DCFG) & ~DCFG_DEVADDR_MASK) | DCFG_DEVADDR(wValue & 0x7F));
			ep0_send(0, 0, 0);
			return;
		case 9:		/* SET_CONFIGURATION */
			if ((wValue & 0xFF) == 1) {
				activate_endpoints();
				if (us.state < USBSER_CONFIGURED)
					us.state = USBSER_CONFIGURED;
			} else {
				deactivate_endpoints();
				us.state = USBSER_ATTACHED;
			}
			ep0_send(0, 0, 0);
			return;
		case 8: {	/* GET_CONFIGURATION */
			us.ep0_buf[0] = us.state >= USBSER_CONFIGURED ? 1 : 0;
			ep0_send(us.ep0_buf, 1, wLength);
			return;
		}
		case 0:		/* GET_STATUS */
			us.ep0_buf[0] = 0;
			us.ep0_buf[1] = 0;
			ep0_send(us.ep0_buf, 2, wLength);
			return;
		case 10:	/* GET_INTERFACE */
			us.ep0_buf[0] = 0;
			ep0_send(us.ep0_buf, 1, wLength);
			return;
		case 1:		/* CLEAR_FEATURE */
		case 3:		/* SET_FEATURE */
		case 11:	/* SET_INTERFACE */
			ep0_send(0, 0, 0);
			return;
		}
	} else if (type == 1) {
		switch (bRequest) {
		case 0x20:	/* SET_LINE_CODING: 7 bytes follow in a data stage */
			us.ctrl_out_pending = 1;
			return;		/* EP0 OUT is already armed by the caller */
		case 0x21:	/* GET_LINE_CODING */
			ep0_send(us.line_coding, sizeof(us.line_coding), wLength);
			return;
		case 0x22:	/* SET_CONTROL_LINE_STATE: bit 0 is DTR */
			if (us.state >= USBSER_CONFIGURED)
				us.state = (wValue & 1) ? USBSER_OPEN : USBSER_CONFIGURED;
			ep0_send(0, 0, 0);
			return;
		case 0x23:	/* SEND_BREAK */
			ep0_send(0, 0, 0);
			return;
		}
	}
	ep0_stall();
}

/* ---- Bus events ---- */

static void
bus_reset(void)
{
	deactivate_endpoints();
	flush_fifos();
	wr(DCFG, rd(DCFG) & ~DCFG_DEVADDR_MASK);
	wr(DIEPINT(0), 0xFF);
	wr(DOEPINT(0), 0xFF);
	us.ctrl_out_pending = 0;
	us.bus_resets++;
	us.state = USBSER_ATTACHED;
	ep0_arm_out();
}

static void
enum_done(void)
{
	/* EP0 max packet size 64 (encoding 0), clear any global NAKs. */
	wr(DIEPCTL(0), rd(DIEPCTL(0)) & ~3u);
	wr(DCTL, rd(DCTL) | DCTL_CGNPINNAK | DCTL_CGOUTNAK);
	ep0_arm_out();
}

static void
rx_packet(void)
{
	uint32_t st = rd(GRXSTSP);
	uint32_t ep = GRXSTS_EPNUM(st), bcnt = GRXSTS_BCNT(st);

	switch (GRXSTS_PKTSTS(st)) {
	case PKTSTS_SETUP_DATA:
		fifo_read(us.setup, bcnt, sizeof(us.setup));
		break;
	case PKTSTS_SETUP_DONE:
		us.setups++;
		wr(DOEPINT(0), 0xFF);
		ep0_arm_out();
		handle_setup();
		break;
	case PKTSTS_OUT_DATA:
		if (ep == 1) {
			uint8_t pkt[BULK_MPS];
			fifo_read(pkt, bcnt, sizeof(pkt));
			for (uint32_t i = 0; i < bcnt && i < sizeof(pkt); i++) {
				if (us.rx_head - us.rx_tail < RX_RING)
					us.rx[us.rx_head++ & (RX_RING - 1)] = pkt[i];
			}
		} else {
			uint8_t pkt[EP0_MPS];
			fifo_read(pkt, bcnt, sizeof(pkt));
			if (ep == 0 && us.ctrl_out_pending && bcnt > 0) {
				for (uint32_t i = 0; i < sizeof(us.line_coding) && i < bcnt; i++)
					us.line_coding[i] = pkt[i];
				us.ctrl_out_pending = 0;
				ep0_send(0, 0, 0);	/* status stage */
			}
		}
		break;
	case PKTSTS_OUT_DONE:
		if (ep == 1) {
			ep1_out_arm();
		} else if (ep == 0) {
			ep0_arm_out();
		}
		break;
	default:
		/* Global OUT NAK and the like: nothing to read. */
		if (bcnt)
			fifo_read(0, bcnt, 0);
		break;
	}
}

static void
tx_kick(void)
{
	if (us.state < USBSER_CONFIGURED || us.tx_head == us.tx_tail)
		return;
	if (rd(DIEPCTL(1)) & EPCTL_EPENA)
		return;		/* previous packet not taken by the host yet */
	if (tx_fifo_space_words(1) < BULK_MPS / 4)
		return;

	uint8_t pkt[BULK_TX_CHUNK];
	uint32_t n = 0;
	while (n < BULK_TX_CHUNK && us.tx_tail != us.tx_head)
		pkt[n++] = us.tx[us.tx_tail++ & (TX_RING - 1)];

	wr(DIEPINT(1), 0xFF);
	wr(DIEPTSIZ(1), TSIZ_PKTCNT(1) | n);
	wr(DIEPCTL(1), rd(DIEPCTL(1)) | EPCTL_EPENA | EPCTL_CNAK);
	fifo_write(1, pkt, n);
}

/* ---- Public interface ---- */

int
usbser_init(uintptr_t usb_base, uintptr_t timer_clo)
{
	us.base = usb_base;
	us.clo = (volatile uint32_t *)timer_clo;
	us.state = USBSER_OFF;
	us.rx_head = us.rx_tail = 0;
	us.bus_resets = us.setups = us.suspends = 0;
	us.ep1_out_paused = 0;
	/* 115200 8N1, reported to hosts that ask; the USB link ignores it. */
	us.line_coding[0] = 0x00; us.line_coding[1] = 0xC2; us.line_coding[2] = 0x01;
	us.line_coding[3] = 0x00; us.line_coding[4] = 0; us.line_coding[5] = 0;
	us.line_coding[6] = 8;

	dmb();
	/* Synopsys cores identify as 0x4F54xxxx ("OT"). */
	if ((rd(GSNPSID) & 0xFFFF0000u) != 0x4F540000u)
		return USBSER_ERR_NO_CORE;

	wr(PCGCCTL, 0);				/* ungate clocks */
	wr(DCTL, rd(DCTL) | DCTL_SFTDISCON);	/* invisible to the host while we set up */
	wr(GAHBCFG, 0);				/* no interrupts, no DMA: slave mode */

	if (wait_reg(GRSTCTL, GRSTCTL_AHBIDLE, GRSTCTL_AHBIDLE, 100000) != 0)
		return USBSER_ERR_RESET;
	wr(GRSTCTL, GRSTCTL_CSFTRST);
	if (wait_reg(GRSTCTL, GRSTCTL_CSFTRST, 0, 100000) != 0)
		return USBSER_ERR_RESET;
	if (wait_reg(GRSTCTL, GRSTCTL_AHBIDLE, GRSTCTL_AHBIDLE, 100000) != 0)
		return USBSER_ERR_RESET;
	delay_us(1000);

	/*
	 * The firmware can leave the PHY set up for host mode (register 0x18 =
	 * 0x10). The D+ pull-up then never appears, so the host does not see us
	 * although the core looks healthy. 0x342 is the open firmware's device
	 * mode value. It also sets register 0x15 to 0x1111 for device mode, but
	 * on a Pi Zero v1.3 that keeps the line low, so use the host value. Set
	 * both: a core reset or a chained PiBoot does not reset the PHY.
	 */
	phy_write(0x15, 0x110);
	phy_write(0x18, 0x342);

	/* Device mode regardless of the ID pin; turnaround time for the PHY width. */
	uint32_t cfg = rd(GUSBCFG) & ~(GUSBCFG_FORCEHOST | GUSBCFG_TRDT_MASK);
	cfg |= GUSBCFG_FORCEDEV | GUSBCFG_TRDT((cfg & GUSBCFG_PHYIF16) ? 5 : 9);
	if (usbser_quirks & USBSER_Q_NO_TERMSEL)
		cfg &= ~GUSBCFG_TERMSELDLPULSE;
	wr(GUSBCFG, cfg);
	delay_us(25000);			/* mode change takes up to 25 ms */
	if (rd(GINTSTS) & GINTSTS_CURMOD_HOST)
		return USBSER_ERR_HOST_MODE;

	if (usbser_quirks & USBSER_Q_FORCE_SESSION)
		wr(GOTGCTL, rd(GOTGCTL) | GOTGCTL_BVALOEN | GOTGCTL_BVALOVAL);

	us.dedicated_fifos = (rd(GHWCFG4) & GHWCFG4_DEDFIFO) != 0;
	wr(GAHBCFG, GAHBCFG_NPTXFEMPLVL);
	wr(GINTMSK, 0);
	wr(DCFG, DCFG_DEVSPD_FS);
	wr(DIEPMSK, 0);
	wr(DOEPMSK, 0);
	wr(DAINTMSK, 0);

	wr(GRXFSIZ, RXFIFO_WORDS);
	wr(GNPTXFSIZ, (TXFIFO0_WORDS << 16) | RXFIFO_WORDS);
	wr(DIEPTXF(1), (TXFIFO1_WORDS << 16) | (RXFIFO_WORDS + TXFIFO0_WORDS));
	wr(DIEPTXF(2), (TXFIFO2_WORDS << 16) | (RXFIFO_WORDS + TXFIFO0_WORDS + TXFIFO1_WORDS));
	flush_fifos();

	deactivate_endpoints();
	wr(GINTSTS, 0xFFFFFFFFu);
	us.state = USBSER_WAITING;
	wr(DCTL, rd(DCTL) & ~DCTL_SFTDISCON);	/* connect: pull D+ up */
	dmb();
	return 0;
}

void
usbser_poll(void)
{
	if (us.state == USBSER_OFF)
		return;
	dmb();
	for (int budget = 16; budget > 0; budget--) {
		uint32_t gint = rd(GINTSTS);
		if (gint & GINTSTS_USBRST) {
			wr(GINTSTS, GINTSTS_USBRST);
			bus_reset();
			continue;
		}
		if (gint & GINTSTS_ENUMDONE) {
			wr(GINTSTS, GINTSTS_ENUMDONE);
			enum_done();
			continue;
		}
		if (gint & GINTSTS_USBSUSP) {
			us.suspends++;
			wr(GINTSTS, GINTSTS_USBSUSP);	/* suspend: keep state, host will resume */
		}
		if (gint & GINTSTS_RXFLVL) {
			rx_packet();
			continue;
		}
		break;
	}
	/* Interrupt bits are set whether or not they are masked; keep them clear. */
	wr(DIEPINT(0), 0xFF);
	wr(DIEPINT(1), 0xFF);
	if (us.ep1_out_paused && us.state >= USBSER_CONFIGURED)
		ep1_out_arm();
	tx_kick();
	dmb();
}

void
usbser_putc(char c)
{
	if (us.tx_head - us.tx_tail < TX_RING)
		us.tx[us.tx_head++ & (TX_RING - 1)] = (uint8_t)c;
}

uint32_t
usbser_room(void)
{
	return TX_RING - (us.tx_head - us.tx_tail);
}

int
usbser_write(const uint8_t *buf, uint32_t len)
{
	if (TX_RING - (us.tx_head - us.tx_tail) < len)
		return 0;
	for (uint32_t i = 0; i < len; i++)
		us.tx[us.tx_head++ & (TX_RING - 1)] = buf[i];
	return 1;
}

void
usbser_enable_interrupts(void)
{
	if (us.state == USBSER_OFF)
		return;
	dmb();
	wr(DIEPMSK, DIEPMSK_XFERCOMPL);
	wr(DAINTMSK, 1u << 1);			/* EP1 IN: a transfer went out */
	wr(GINTMSK, GINTSTS_RXFLVL | GINTSTS_USBRST | GINTSTS_ENUMDONE |
	    GINTSTS_USBSUSP | GINTSTS_IEPINT);
	wr(GAHBCFG, rd(GAHBCFG) | GAHBCFG_GLBLINTRMSK);
	dmb();
}

int
usbser_getc(void)
{
	if (us.rx_tail == us.rx_head)
		return -1;
	return us.rx[us.rx_tail++ & (RX_RING - 1)];
}

uint32_t
usbser_read(uint8_t *buf, uint32_t len)
{
	uint32_t n = 0;
	while (n < len && us.rx_tail != us.rx_head)
		buf[n++] = us.rx[us.rx_tail++ & (RX_RING - 1)];
	return n;
}

void
usbser_shutdown(uint32_t drain_timeout_us)
{
	if (us.state == USBSER_OFF)
		return;
	uint32_t start = now_us();
	while (us.state >= USBSER_CONFIGURED && now_us() - start < drain_timeout_us &&
	    (us.tx_head != us.tx_tail || (rd(DIEPCTL(1)) & EPCTL_EPENA)))
		usbser_poll();
	wr(DCTL, rd(DCTL) | DCTL_SFTDISCON);	/* the host sees an unplug */
	wr(GAHBCFG, rd(GAHBCFG) & ~GAHBCFG_GLBLINTRMSK);
	dmb();
	us.state = USBSER_OFF;
	/*
	 * Stay off the bus long enough for the host to notice. A blip of a few
	 * milliseconds can leave a Windows program holding a dead COM handle
	 * while the port silently comes back under the same name.
	 */
	start = now_us();
	while (now_us() - start < 500000)
		;
}

enum usbser_state
usbser_state(void)
{
	return us.state;
}

const char *
usbser_strerror(int err)
{
	switch (err) {
	case 0: return "ok";
	case USBSER_ERR_NO_CORE: return "no DWC2 core at that address (not powered?)";
	case USBSER_ERR_RESET: return "core soft reset timed out";
	case USBSER_ERR_HOST_MODE: return "core stayed in host mode";
	default: return "unknown error";
	}
}

void
usbser_get_debug(struct usbser_debug *d)
{
	dmb();
	d->bus_resets = us.bus_resets;
	d->setups = us.setups;
	d->suspends = us.suspends;
	d->gotgctl = rd(GOTGCTL);
	d->gusbcfg = rd(GUSBCFG);
	d->gintsts = rd(GINTSTS);
	d->dcfg = rd(DCFG);
	d->dctl = rd(DCTL);
	d->dsts = rd(DSTS);
	dmb();
}

uint32_t
usbser_pending(void)
{
	return us.tx_head - us.tx_tail;
}
