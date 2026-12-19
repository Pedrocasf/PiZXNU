/* PL011 UART0 on GPIO 14/15, 115200 8N1. Assumes init_uart_clock=48000000
 * in config.txt (see boot/config.txt). */
#include "piboot.h"

#define UART(r)	(BCM2835_UART0_BASE + (r))
#define GPIO(r)	(BCM2835_GPIO_BASE + (r))

static void delay(int n)
{
	while (n--)
		__asm__ volatile("nop");
}

void uart_init(void)
{
	/* The firmware may still be sending; let it finish before reprogramming. */
	while (mmio_read(UART(PL011_FR)) & PL011_FR_BUSY)
		;
	mmio_write(UART(PL011_CR), 0);

	/*
	 * On the Zero W the firmware routes the PL011 to the Bluetooth chip on
	 * GPIO 32/33 (ALT3). Without a Linux device tree, dtoverlay=disable-bt
	 * does nothing, so release those pins here (inputs) and use GPIO 14/15.
	 */
	uint32_t sel3 = mmio_read(GPIO(GPIO_GPFSEL3));
	sel3 &= ~((7u << 6) | (7u << 9));
	mmio_write(GPIO(GPIO_GPFSEL3), sel3);

	/*
	 * GPIO14/15 to ALT0 (TXD0/RXD0). RXD gets a pull-up: with no adapter
	 * attached it would float and the UART would read noise as 0x00 bytes.
	 */
	uint32_t sel = mmio_read(GPIO(GPIO_GPFSEL1));
	sel &= ~((7u << 12) | (7u << 15));
	sel |= (4u << 12) | (4u << 15);
	mmio_write(GPIO(GPIO_GPFSEL1), sel);
	mmio_write(GPIO(GPIO_GPPUD), 0);		/* GPIO14: no pull */
	delay(150);
	mmio_write(GPIO(GPIO_GPPUDCLK0), 1u << 14);
	delay(150);
	mmio_write(GPIO(GPIO_GPPUDCLK0), 0);
	mmio_write(GPIO(GPIO_GPPUD), 2);		/* GPIO15: pull up */
	delay(150);
	mmio_write(GPIO(GPIO_GPPUDCLK0), 1u << 15);
	delay(150);
	mmio_write(GPIO(GPIO_GPPUDCLK0), 0);
	mmio_write(GPIO(GPIO_GPPUD), 0);

	mmio_write(UART(PL011_ICR), 0x7ff);
	/* 48 MHz / (16 * 115200) = 26.0417: IBRD 26, FBRD round(0.0417 * 64) = 3 */
	mmio_write(UART(PL011_IBRD), 26);
	mmio_write(UART(PL011_FBRD), 3);
	mmio_write(UART(PL011_LCRH), PL011_LCRH_WLEN8 | PL011_LCRH_FEN);
	mmio_write(UART(PL011_CR), PL011_CR_UARTEN | PL011_CR_TXE | PL011_CR_RXE);
}

void uart_putc(char c)
{
	while (mmio_read(UART(PL011_FR)) & PL011_FR_TXFF)
		;
	mmio_write(UART(PL011_DR), (uint32_t)(unsigned char)c);
}

int uart_getc(void)
{
	while (!(mmio_read(UART(PL011_FR)) & PL011_FR_RXFE)) {
		uint32_t dr = mmio_read(UART(PL011_DR));
		if (!(dr & PL011_DR_ERRORS))	/* drop line noise and breaks */
			return (int)(dr & 0xff);
	}
	return -1;
}
