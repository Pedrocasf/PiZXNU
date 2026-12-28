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
#include <pexpert/arm/console_net.h>
#include <pexpert/arm/console_screen.h>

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
 * console get every character. USB needs usbser_poll() both to move the queue
 * out and to answer the host; once the kernel runs, a timer interrupt sees to
 * that (pe_arm_console_tick), so everything here keeps interrupts away.
 */
extern uint32_t crc32(uint32_t crc, const void *buf, __SIZE_TYPE__ size);
extern void pe_arm_reset(void) __attribute__((noreturn));

void	cnputc(char c);
void	cnputc_unbuffered(char c);
void	cnputcusr(char c);
int	cngetc(void);
int	_serial_getc(int unit, int line, boolean_t wait, boolean_t raw);
int	pe_arm_console_tick(void);
void	pe_arm_console_intr(void);
void	pe_arm_console_start_interrupts(void);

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

/* What comes in is read separately for each of the console's two ways. */
#define FROM_USB	0
#define FROM_UART	1

static struct source {
	int		(*getc)(void);
	uint8_t		kind;		/* 0 outside a command, 1 at the letter */
	uint8_t		digits;
	uint32_t	value;
	uint32_t	magic_match;
	uint32_t	idle;		/* ticks since a byte of a command */
	uint32_t	frame_got;	/* with its length and checksum */
	uint32_t	frame_length;
	uint8_t		frame[PE_ARM_NET_FRAME_MAX + 4];
} sources[2] = {
	{ .getc = usbser_getc },
	{ .getc = serial_getc },
};

/* The network (pexpert/arm/console_net.h). */
#define NET_SILENCE	600	/* ticks without a word from the PC: it is gone */
#define NET_LOG_ROOM	4096u	/* of the USB queue, left for other output */

static const pe_arm_net_handler_t *net_handler;
static void	*net_context;
static int	net_up, net_from, net_wants_room;
static uint32_t	net_idle;

static void
net_link(int up, int from)
{
	net_idle = 0;
	net_from = from;
	if (up == net_up)
		return;
	net_up = up;
	net_wants_room = 0;
	if (net_handler)
		net_handler->link(net_context, up);
}

void
pe_arm_set_net_handler(const pe_arm_net_handler_t *handler, void *context)
{
	uint32_t s = irq_off();

	net_handler = handler;
	net_context = context;
	if (net_up)
		handler->link(context, 1);
	irq_restore(s);
}

int
pe_arm_net_send(const uint8_t *frame, uint32_t length)
{
	static uint8_t packet[PE_ARM_NET_FRAME_MAX + 6];
	uint32_t s, i, crc;
	int sent = 1;

	if (length > PE_ARM_NET_FRAME_MAX)
		return 1;
	s = irq_off();
	if (!net_up)
		goto out;
	packet[0] = PE_ARM_INPUT_ESCAPE;
	packet[1] = 'n';
	packet[2] = (uint8_t)length;
	packet[3] = (uint8_t)(length >> 8);
	for (i = 0; i < length; i++)
		packet[4 + i] = frame[i];
	crc = crc32(0, frame, length);
	packet[4 + length] = (uint8_t)crc;
	packet[5 + length] = (uint8_t)(crc >> 8);
	length += 6;
	if (net_from == FROM_UART) {
		for (i = 0; i < length; i++)
			serial_putc((char)packet[i]);
	} else if (usbser_room() < length + NET_LOG_ROOM) {
		net_wants_room = 1;
		sent = 0;
	} else {
		(void)usbser_write(packet, length);
		usbser_poll();
	}
out:
	irq_restore(s);
	return sent;
}

/* The screen (pexpert/arm/console_screen.h). */
#define SCREEN_SILENCE	600	/* ticks */
#define SCREEN_QUEUE	8192u	/* bytes on their way, at most, for the next */

static pe_arm_screen_handler_t	screen_handler;
static void	*screen_context;
static int	screen_wanted, screen_from;
static uint32_t	screen_idle;

static void
screen_request(int wanted, int from)
{
	if (wanted && !screen_wanted)
		wanted = 2;
	screen_idle = 0;
	screen_from = from;
	screen_wanted = wanted != 0;
	if (screen_handler)
		screen_handler(screen_context, wanted);
}

void
pe_arm_set_screen_handler(pe_arm_screen_handler_t handler, void *context)
{
	uint32_t s = irq_off();

	screen_handler = handler;
	screen_context = context;
	if (screen_wanted)
		handler(context, 2);
	irq_restore(s);
}

int
pe_arm_screen_send(const uint8_t *data, uint32_t length)
{
	static uint32_t empty;		/* the USB queue's size */
	uint8_t head[4], tail[2];
	uint32_t s, i, crc;
	int sent = 1;

	if (length > PE_ARM_SCREEN_MAX)
		return 1;
	head[0] = PE_ARM_INPUT_ESCAPE;
	head[1] = 's';
	head[2] = (uint8_t)length;
	head[3] = (uint8_t)(length >> 8);
	crc = crc32(0, data, length);
	tail[0] = (uint8_t)crc;
	tail[1] = (uint8_t)(crc >> 8);
	s = irq_off();
	if (!screen_wanted)
		goto out;
	if (screen_from == FROM_UART) {
		for (i = 0; i < sizeof(head); i++)
			serial_putc((char)head[i]);
		for (i = 0; i < length; i++)
			serial_putc((char)data[i]);
		for (i = 0; i < sizeof(tail); i++)
			serial_putc((char)tail[i]);
		goto out;
	}
	if (usbser_room() > empty)
		empty = usbser_room();
	if (empty - usbser_room() > SCREEN_QUEUE ||
	    usbser_room() < length + 6 + NET_LOG_ROOM) {
		sent = 0;
	} else {
		(void)usbser_write(head, sizeof(head));
		(void)usbser_write(data, length);
		(void)usbser_write(tail, sizeof(tail));
	}
	usbser_poll();
out:
	irq_restore(s);
	return sent;
}

/* A byte of a frame. */
static void
net_byte(struct source *from, uint8_t c)
{
	uint32_t crc, length;

	from->frame[from->frame_got++] = c;
	if (from->frame_got < 2)
		return;
	if (from->frame_got == 2) {
		length = from->frame[0] | (uint32_t)from->frame[1] << 8;
		from->frame_length = length;
		if (length < PE_ARM_NET_FRAME_MIN ||
		    length > PE_ARM_NET_FRAME_MAX)
			from->kind = 0;
		return;
	}
	length = from->frame_length;
	if (from->frame_got < length + 4)
		return;
	from->kind = 0;
	crc = crc32(0, from->frame + 2, length);
	if (from->frame[length + 2] == (uint8_t)crc &&
	    from->frame[length + 3] == (uint8_t)(crc >> 8) &&
	    net_up && net_handler)
		net_handler->frame(net_context, from->frame + 2, length);
}

/*
 * Touches, buttons, the time (pexpert/arm/console_input.h) and the network.
 * Returns 1 if c belongs to such a command; anything unexpected ends it.
 */
static int
input_command(struct source *from, int c)
{
	pe_arm_input_t in;

	from->idle = 0;
	if (from->kind == 'n') {
		net_byte(from, (uint8_t)c);
		return 1;
	}
	if (c == PE_ARM_INPUT_ESCAPE) {
		from->kind = 1;
		return 1;
	}
	if (from->kind == 0)
		return 0;
	if (from->kind == 1) {
		from->kind = (c == 't' || c == 'u' || c == 'k' || c == 'h' ||
		    c == 'c' || c == 'l' || c == 'n' || c == 's' ||
		    c == 'r') ?
		    (uint8_t)c : 0;
		from->digits = 0;
		from->value = 0;
		from->frame_got = 0;
		return from->kind != 0;
	}
	if (c >= '0' && c <= '9')
		c -= '0';
	else if (c >= 'a' && c <= 'f')
		c -= 'a' - 10;
	else {
		from->kind = 0;
		return 0;
	}
	from->value = from->value << 4 | (uint32_t)c;
	if (++from->digits < (from->kind == 'k' || from->kind == 'h' ? 5 :
	    from->kind == 'r' ? 1 : 8))
		return 1;
	in.x = in.y = in.seconds = in.usage = in.down = 0;
	if (from->kind == 'l') {
		from->kind = 0;
		net_link(from->value != 0, (int)(from - sources));
		return 1;
	} else if (from->kind == 's') {
		from->kind = 0;
		screen_request((int)(from->value & 3), (int)(from - sources));
		return 1;
	} else if (from->kind == 'k' || from->kind == 'h') {
		in.kind = from->kind == 'k' ? PE_ARM_INPUT_KEY :
		    PE_ARM_INPUT_KEYBOARD;
		in.down = (from->value & 0xf) != 0;
		in.usage = (uint16_t)(from->value >> 4);
	} else if (from->kind == 'r') {
		in.kind = PE_ARM_INPUT_TURN;
		in.usage = (uint16_t)from->value;
	} else if (from->kind == 'c') {
		in.kind = PE_ARM_INPUT_CLOCK;
		in.seconds = from->value;
	} else {
		in.kind = PE_ARM_INPUT_TOUCH;
		in.down = from->kind == 't';
		in.x = from->value >> 16;
		in.y = from->value & 0xffff;
	}
	from->kind = 0;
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
	struct source *from;
	int c;

	for (from = sources; from < sources + 2; from++) {
		while ((c = from->getc()) >= 0) {
			if (input_command(from, c))
				continue;
			if (c == 0x14) {
				status_wanted = 1;
				continue;
			}
			from->magic_match = (c == magic[from->magic_match]) ?
			    from->magic_match + 1 : (c == magic[0]);
			if (from->magic_match == sizeof(magic) - 1) {
				usbser_shutdown(200000);
				pe_arm_reset();
			}
			if (input_head - input_tail < sizeof(input))
				input[input_head++ % sizeof(input)] =
				    (uint8_t)c;
		}
	}
}

/* Move what waits in either direction, with interrupts off. */
static void
console_work(void)
{
	usbser_poll();
	take_input();
	if (net_wants_room && usbser_room() >= 32768) {
		net_wants_room = 0;
		if (net_handler)
			net_handler->room(net_context);
	}
}

/* The USB controller or the UART raised its interrupt. */
void
pe_arm_console_intr(void)
{
	if (uart_base) {
		dmb();
		UART_REG(PL011_ICR) = PL011_INT_RX | PL011_INT_RT;
		dmb();
	}
	console_work();
}

void
pe_arm_console_start_interrupts(void)
{
	usbser_enable_interrupts();
	if (uart_base) {
		dmb();
		UART_REG(PL011_IMSC) = PL011_INT_RX | PL011_INT_RT;
		dmb();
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

	struct source *from;

	console_work();
	/* A command that stopped half way would swallow what comes next. */
	for (from = sources; from < sources + 2; from++)
		if (from->kind && ++from->idle > 50)
			from->kind = 0;
	if (net_up && ++net_idle > NET_SILENCE)
		net_link(0, net_from);
	if (screen_wanted && ++screen_idle > SCREEN_SILENCE)
		screen_request(0, screen_from);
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
