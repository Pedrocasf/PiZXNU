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
#include <pexpert/arm/console_input.h>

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

static uint8_t	input[256];			/* what was typed */
static uint32_t	input_head, input_tail;		/* free-running */
static int	status_wanted;			/* a Ctrl-T came in */

static pe_arm_input_handler_t	input_handler;
static void			*input_context;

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

void
pe_arm_set_input_handler(pe_arm_input_handler_t handler, void *context)
{
	uint32_t s = irq_off();

	input_handler = handler;
	input_context = context;
	irq_restore(s);
}

/*
 * Touches, buttons and the time (pexpert/arm/console_input.h). Returns 1 if c belongs
 * to such a command; anything unexpected ends it.
 */
static int
input_command(int c)
{
	static uint8_t kind, digits;		/* kind: 0 outside, 1 at the letter */
	static uint32_t value;
	pe_arm_input_t in;

	if (c == PE_ARM_INPUT_ESCAPE) {
		kind = 1;
		return 1;
	}
	if (kind == 0)
		return 0;
	if (kind == 1) {
		kind = (c == 't' || c == 'u' || c == 'k' ||
		    c == 'c') ? (uint8_t)c : 0;
		digits = 0;
		value = 0;
		return kind != 0;
	}
	if (c >= '0' && c <= '9')
		c -= '0';
	else if (c >= 'a' && c <= 'f')
		c -= 'a' - 10;
	else {
		kind = 0;
		return 0;
	}
	value = value << 4 | (uint32_t)c;
	if (++digits < (kind == 'k' ? 5 : 8))
		return 1;
	in.x = in.y = in.seconds = in.usage = in.down = 0;
	if (kind == 'k') {
		in.kind = PE_ARM_INPUT_KEY;
		in.down = (value & 0xf) != 0;
		in.usage = (uint16_t)(value >> 4);
	} else if (kind == 'c') {
		in.kind = PE_ARM_INPUT_CLOCK;
		in.seconds = value;
	} else {
		in.kind = PE_ARM_INPUT_TOUCH;
		in.down = kind == 't';
		in.x = value >> 16;
		in.y = value & 0xffff;
	}
	kind = 0;
	if (input_handler)
		input_handler(input_context, &in);
	return 1;
}

/*
 * Read what came in, with interrupts off. PIZXNU_RESET_MAGIC from
 * tools/piload restarts the board.
 */
static void
take_input(void)
{
	static const char magic[] = PIZXNU_RESET_MAGIC;
	static uint32_t match;
	int c;

	while ((c = any_getc()) >= 0) {
		if (c == 0x14) {
			status_wanted = 1;
			continue;
		}
		if (input_command(c))
			continue;
		match = (c == magic[match]) ? match + 1 : (c == magic[0]);
		if (match == sizeof(magic) - 1) {
			usbser_shutdown(200000);
			pe_arm_reset();
		}
		if (input_head - input_tail < sizeof(input))
			input[input_head++ % sizeof(input)] = (uint8_t)c;
	}
}

int
cngetc(void)
{
	uint32_t s = irq_off();
	int c = -1;

	take_input();
	if (input_head != input_tail)
		c = input[input_tail++ % sizeof(input)];
	irq_restore(s);
	return c;
}

/*
 * Keep the USB console alive and read what came in; returns 1 for a Ctrl-T,
 * which asks for a report on all threads. Runs in the timer interrupt.
 */
int
pe_arm_console_tick(void)
{
	int status;

	usbser_poll();
	take_input();
	status = status_wanted;
	status_wanted = 0;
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
