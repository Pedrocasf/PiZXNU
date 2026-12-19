/*
 * PiZXNU: serial console on the BCM2835's PL011 UART0, behind the same
 * serial_init/serial_putc/serial_getc interface pexpert/i386 provides.
 * PiBoot has already set the pins and the baud rate; this only needs the
 * UART's virtual address.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#include <stdint.h>
#include <mach/boolean.h>
#include <pexpert/arm/bcm2835.h>
#include <pexpert/arm/usbserial.h>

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


/*
 * The console interface shared xnu code links against (osfmk/kern/printf.c,
 * osfmk/console/serial_general.c). Both the PL011 and the polled USB serial
 * console get every character; the USB side needs usbser_poll() to move the
 * queue out of the controller.
 */
extern void usbser_poll(void);
extern void usbser_putc(char c);
extern int  usbser_getc(void);

void	cnputc(char c);
void	cnputc_unbuffered(char c);
void	cnputcusr(char c);
int	cngetc(void);
int	_serial_getc(int unit, int line, boolean_t wait, boolean_t raw);

void
cnputc(char c)
{
	serial_putc(c);
	usbser_putc(c);
	usbser_poll();
}

void
cnputc_unbuffered(char c)
{
	cnputc(c);
}

void
cnputcusr(char c)
{
	cnputc(c);
}

int
cngetc(void)
{
	int c = usbser_getc();

	if (c >= 0)
		return c;
	return serial_getc();
}

/*
 * The serial line discipline's character source. wait is honored by
 * spinning with interrupts enabled; serial_keyboard_poll() passes wait=0.
 */
int
_serial_getc(int unit, int line, boolean_t wait, boolean_t raw)
{
	int c;

	(void)unit;
	(void)line;
	(void)raw;
	for (;;) {
		c = serial_getc();
		if (c >= 0)
			return c;
		c = usbser_getc();
		if (c >= 0)
			return c;
		if (!wait)
			return -1;
		usbser_poll();
	}
}

uint32_t cons_ops_index = 0;	/* SERIAL_CONS_OPS */
uint32_t nconsops = 1;
