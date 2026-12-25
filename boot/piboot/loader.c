/*
 * Load window: for a few seconds after reset PiBoot accepts an image from a
 * host, over the USB serial console or the GPIO UART, so that new kernels
 * (or a new PiBoot) can be tried without touching the SD card.
 *
 * Protocol (integers little-endian):
 *   host -> Pi   "PZXL" u32 type, u32 length, u32 crc32 of the payload
 *                type 0: Mach-O kernel; type 1: PiBoot image (kernel.img)
 *   Pi -> host   "PZXL-READY\n" twice a second while the window is open
 *                (on USB only once the host has opened the port)
 *   Pi -> host   "PZXL-GO\n", or "PZXL-NO <reason>\n" (then keep waiting)
 *   host -> Pi   length bytes of payload
 *   Pi -> host   "PZXL-OK\n", or "PZXL-BAD <reason>\n" (then keep waiting)
 * Anything else the host sends is ignored, so a terminal can stay attached.
 * tools/piload.py and tools/piload.ps1 implement the host side.
 */
#include "piboot.h"
#include <pexpert/arm/usbserial.h>

enum chan { CHAN_NONE = -1, CHAN_USB = 0, CHAN_UART = 1 };

void (*loader_tick)(void);

static uint32_t crc_table[256];

static void crc32_init(void)
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i;
		for (int k = 0; k < 8; k++)
			c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
		crc_table[i] = c;
	}
}

static uint32_t now_us(void)
{
	return mmio_read(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO);
}

/* One byte from a channel, or -1. Keeps USB serviced. */
static int chan_getc(enum chan c)
{
	if (c == CHAN_USB) {
		usbser_poll();
		return usb_up ? usbser_getc() : -1;
	}
	return uart_getc();
}

static void chan_puts(enum chan c, const char *s)
{
	if (c == CHAN_USB && (!usb_up || usbser_state() < USBSER_CONFIGURED))
		return;
	for (; *s; s++) {
		if (c == CHAN_USB)
			usbser_putc(*s);
		else
			uart_putc(*s);
	}
	if (c == CHAN_USB) {
		/* Make sure the reply leaves before we go quiet reading data. */
		uint32_t start = now_us();
		while (usbser_pending() && now_us() - start < 100000)
			usbser_poll();
	}
}

/* Reads exactly n bytes from c, or fails after idle_us without data. */
static int chan_read(enum chan c, uint8_t *dst, uint32_t n, uint32_t idle_us, uint32_t *crc)
{
	uint32_t got = 0, last = now_us(), next_report = 1u << 20;
	uint32_t cr = crc ? *crc : 0;
	while (got < n) {
		uint32_t k = 0;
		if (c == CHAN_USB) {
			usbser_poll();
			k = usbser_read(dst + got, n - got);
		} else {
			int b = uart_getc();
			if (b >= 0) {
				dst[got] = (uint8_t)b;
				k = 1;
			}
		}
		if (k == 0) {
			if (now_us() - last > idle_us)
				return -1;
			continue;
		}
		if (crc)
			for (uint32_t i = 0; i < k; i++)
				cr = crc_table[(cr ^ dst[got + i]) & 0xFF] ^ (cr >> 8);
		got += k;
		last = now_us();
		if (c == CHAN_USB && got >= next_report && n >= (2u << 20)) {
			printf("  %u KB of %u KB\n", got >> 10, n >> 10);
			next_report += 1u << 20;
		}
	}
	if (crc)
		*crc = cr;
	return 0;
}

static uint32_t le32(const uint8_t *p)
{
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

int loader_window(uint32_t wait_us, uint32_t staging, uint32_t staging_size,
		  struct loaded_image *out)
{
	static const char magic[4] = { 'P', 'Z', 'X', 'L' };
	uint32_t matched[2] = { 0, 0 };
	uint32_t start = now_us(), deadline = wait_us, next_ready = 0;
	enum usbser_state last_usb = usb_up ? usbser_state() : USBSER_OFF;

	if (wait_us == 0)
		return -1;
	crc32_init();
	printf("Load window open for %u s (USB console or UART; tools/piload)\n", wait_us / 1000000);

	for (;;) {
		uint32_t elapsed = now_us() - start;
		if (elapsed > deadline)
			break;

		/* Give a host that just configured us, or opened the port, time to talk. */
		if (usb_up) {
			enum usbser_state st = usbser_state();
			if (st != last_usb && st >= USBSER_CONFIGURED && deadline < elapsed + 3000000)
				deadline = elapsed + 3000000;
			last_usb = st;
		}

		/* LED: quick flicker while the window is open. */
		if (loader_tick)
			loader_tick();
		else
			led_set((elapsed >> 16) & 1);

		if (elapsed >= next_ready) {
			next_ready = elapsed + 500000;
			if (usb_up && usbser_state() == USBSER_OPEN)
				chan_puts(CHAN_USB, "PZXL-READY\n");
			chan_puts(CHAN_UART, "PZXL-READY\n");
		}

		for (int c = CHAN_USB; c <= CHAN_UART; c++) {
			int b = chan_getc((enum chan)c);
			if (b < 0)
				continue;
			if ((char)b == magic[matched[c]]) {
				matched[c]++;
			} else {
				matched[c] = ((char)b == magic[0]) ? 1 : 0;
				continue;
			}
			if (matched[c] < 4)
				continue;
			matched[c] = 0;

			uint8_t hdr[12];
			if (chan_read((enum chan)c, hdr, sizeof(hdr), 2000000, 0) != 0) {
				chan_puts((enum chan)c, "PZXL-NO header timeout\n");
				continue;
			}
			uint32_t type = le32(hdr), len = le32(hdr + 4), want_crc = le32(hdr + 8);
			const char *via = c == CHAN_USB ? "USB" : "UART";
			if (type > 1) {
				chan_puts((enum chan)c, "PZXL-NO unknown type\n");
				continue;
			}
			if (len == 0 || len > staging_size) {
				chan_puts((enum chan)c, "PZXL-NO bad length\n");
				continue;
			}
			printf("Receiving %s over %s: %u bytes\n", type ? "PiBoot image" : "kernel",
			       via, len);
			chan_puts((enum chan)c, "PZXL-GO\n");

			uint32_t crc = 0xFFFFFFFFu;
			if (chan_read((enum chan)c, (uint8_t *)staging, len, 5000000, &crc) != 0) {
				printf("Transfer stalled; still waiting\n");
				chan_puts((enum chan)c, "PZXL-BAD stalled\n");
				start = now_us();
				deadline = 10000000;
				next_ready = 0;
				continue;
			}
			crc ^= 0xFFFFFFFFu;
			if (crc != want_crc) {
				printf("CRC mismatch (got %x, want %x); still waiting\n", crc, want_crc);
				chan_puts((enum chan)c, "PZXL-BAD crc\n");
				start = now_us();
				deadline = 10000000;
				next_ready = 0;
				continue;
			}
			chan_puts((enum chan)c, "PZXL-OK\n");
			printf("Received %u bytes over %s, CRC %x\n", len, via, crc);
			out->type = type;
			out->data = (const uint8_t *)staging;
			out->len = len;
			return 0;
		}
	}
	printf("Load window closed, nothing received\n");
	return -1;
}
