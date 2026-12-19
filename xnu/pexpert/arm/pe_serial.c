/*
 * PiZXNU: serial console on the BCM2835's PL011 UART0, behind the same
 * serial_init/serial_putc/serial_getc interface pexpert/i386 provides.
 * PiBoot has already set the pins and the baud rate; this only needs the
 * UART's virtual address.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#include <stdint.h>
#include <pexpert/arm/bcm2835.h>

int  serial_init(void);
void serial_putc(char c);
int  serial_getc(void);
void pe_arm_set_uart_base(uintptr_t vaddr);

static volatile uint32_t *uart_base;

#define UART_REG(off)	(uart_base[(off) / 4])

/* The BCM2835 needs a barrier when switching between peripherals. */
static inline void
dmb(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 5" :: "r"(0) : "memory");
}

void
pe_arm_set_uart_base(uintptr_t vaddr)
{
	uart_base = (volatile uint32_t *)vaddr;
}

int
serial_init(void)
{
	if (uart_base == 0)
		return 0;
	UART_REG(PL011_CR) |= PL011_CR_UARTEN | PL011_CR_TXE | PL011_CR_RXE;
	return 1;
}

void
serial_putc(char c)
{
	if (uart_base == 0)
		return;
	dmb();
	while (UART_REG(PL011_FR) & PL011_FR_TXFF)
		;
	UART_REG(PL011_DR) = (uint32_t)(unsigned char)c;
	dmb();
}

int
serial_getc(void)
{
	int c = -1;
	if (uart_base == 0)
		return -1;
	dmb();
	while (c < 0 && !(UART_REG(PL011_FR) & PL011_FR_RXFE)) {
		uint32_t dr = UART_REG(PL011_DR);
		if (!(dr & PL011_DR_ERRORS))	/* drop line noise and breaks */
			c = (int)(dr & 0xff);
	}
	dmb();
	return c;
}
