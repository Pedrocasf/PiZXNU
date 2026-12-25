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

extern void usbser_poll(void);
extern void usbser_putc(char c);
extern int  usbser_getc(void);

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
 * console get every character. USB needs usbser_poll() both to move the queue
 * out and to answer the host; once the kernel runs, a timer interrupt sees to
 * that (pe_arm_console_tick), so everything here keeps interrupts away.
 */
extern void pe_arm_reset(void) __attribute__((noreturn));

void	cnputc(char c);
void	cnputc_unbuffered(char c);
void	cnputcusr(char c);
int	cngetc(void);
int	_serial_getc(int unit, int line, boolean_t wait, boolean_t raw);
int	pe_arm_console_tick(void);

static uint8_t	input[256];			/* read by the timer interrupt */
static uint32_t	input_head, input_tail;		/* free-running */

static inline uint32_t
irq_off(void)
{
	uint32_t cpsr;

	__asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
	return cpsr;
}

static inline void
irq_restore(uint32_t cpsr)
{
	__asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
}

static int
any_getc(void)
{
	int c = usbser_getc();

	return c >= 0 ? c : serial_getc();
}

void
cnputc(char c)
{
	uint32_t s;

	serial_putc(c);
	s = irq_off();
	usbser_putc(c);
	usbser_poll();
	irq_restore(s);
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
	uint32_t s = irq_off();
	int c = (input_head != input_tail) ?
	    input[input_tail++ % sizeof(input)] : any_getc();

	irq_restore(s);
	return c;
}

/*
 * Keep the USB console alive and read what came in. PIZXNU_RESET_MAGIC from
 * tools/piload restarts the board; returns 1 for a Ctrl-T, which asks for a
 * report on all threads. Runs in the timer interrupt.
 */
int
pe_arm_console_tick(void)
{
	static const char magic[] = PIZXNU_RESET_MAGIC;
	static uint32_t match;
	int c, status = 0;

	usbser_poll();
	while ((c = any_getc()) >= 0) {
		if (c == 0x14) {
			status = 1;
			continue;
		}
		match = (c == magic[match]) ? match + 1 : (c == magic[0]);
		if (match == sizeof(magic) - 1) {
			usbser_shutdown(200000);
			pe_arm_reset();
		}
		if (input_head - input_tail < sizeof(input))
			input[input_head++ % sizeof(input)] = (uint8_t)c;
	}
	return status;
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
	do {
		uint32_t s = irq_off();

		usbser_poll();
		irq_restore(s);
		c = cngetc();
	} while (c < 0 && wait);
	return c;
}

uint32_t cons_ops_index = 0;	/* SERIAL_CONS_OPS */
uint32_t nconsops = 1;
