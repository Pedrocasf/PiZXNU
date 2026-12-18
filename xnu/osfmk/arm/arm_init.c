/*
 * PiZXNU: first C code in the kernel, called by start.s with the MMU on.
 *
 * For now (bring-up phase 1) this brings up the early console, checks what
 * the loader handed over, and stops. It grows into the ARM equivalent of
 * i386_init(): pmap_bootstrap, cpu_data, then machine_startup() ->
 * kernel_bootstrap().
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#include <stdint.h>
#include <stdarg.h>
#include <pexpert/arm/boot.h>
#include <pexpert/arm/bcm2835.h>
#include <arm/early_io.h>

void arm_init(boot_args *args) __attribute__((noreturn));

extern void pe_arm_set_uart_base(uintptr_t vaddr);
extern int  serial_init(void);
extern void serial_putc(char c);
extern void pe_arm_set_periph_base(uintptr_t vaddr);
extern void pe_arm_led_set(int on);
extern void pe_arm_delay_us(uint32_t us);

/*
 * Tiny formatted output for the bring-up console, until osfmk's printf and
 * kprintf are linked in. ARMv6 has no divide instruction, so no division here.
 */
static void
early_puts(const char *s)
{
	for (; *s; s++) {
		if (*s == '\n')
			serial_putc('\r');
		serial_putc(*s);
	}
}

static void
early_hex(uint32_t v)
{
	static const char digits[] = "0123456789abcdef";
	early_puts("0x");
	for (int shift = 28; shift >= 0; shift -= 4)
		serial_putc(digits[(v >> shift) & 0xf]);
}

static void
early_dec(uint32_t v)
{
	static const uint32_t pow10[] = { 1000000000u, 100000000u, 10000000u, 1000000u,
	    100000u, 10000u, 1000u, 100u, 10u, 1u };
	int started = 0;
	for (unsigned i = 0; i < 10; i++) {
		char d = '0';
		while (v >= pow10[i]) {
			v -= pow10[i];
			d++;
		}
		if (d != '0' || started || i == 9) {
			serial_putc(d);
			started = 1;
		}
	}
}

static void
early_printf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			if (*fmt == '\n')
				serial_putc('\r');
			serial_putc(*fmt);
			continue;
		}
		switch (*++fmt) {
		case 'x': early_hex(va_arg(ap, uint32_t)); break;
		case 'u': early_dec(va_arg(ap, uint32_t)); break;
		case 's': early_puts(va_arg(ap, const char *)); break;
		default: serial_putc('?'); break;
		}
	}
	va_end(ap);
}

/* Walks Apple's flattened device tree format (see pexpert/device_tree.h). */
static const uint8_t *
dt_dump_node(const uint8_t *p, int depth)
{
	const uint32_t *hdr = (const uint32_t *)p;
	uint32_t nprops = hdr[0], nkids = hdr[1];
	const char *name = "?";
	const char *compat = 0;

	p += 8;
	for (uint32_t i = 0; i < nprops; i++) {
		const char *pname = (const char *)p;
		uint32_t len = *(const uint32_t *)(p + 32) & 0x7fffffff;
		const char *val = (const char *)(p + 36);
		if (pname[0] == 'n' && pname[1] == 'a' && pname[2] == 'm' && pname[3] == 'e' && !pname[4])
			name = val;
		else if (pname[0] == 'c' && pname[1] == 'o' && pname[2] == 'm' && pname[3] == 'p')
			compat = val;
		p += 36 + ((len + 3) & ~3u);
	}
	for (int i = 0; i < depth; i++)
		early_puts("  ");
	early_printf("%s", name);
	if (compat)
		early_printf(" (%s)", compat);
	early_puts("\n");
	for (uint32_t i = 0; i < nkids; i++)
		p = dt_dump_node(p, depth + 1);
	return p;
}

static uint32_t
read_cpuid(void)
{
	uint32_t v;
	__asm__ volatile("mrc p15, 0, %0, c0, c0, 0" : "=r"(v));
	return v;
}

static uint32_t
read_sctlr(void)
{
	uint32_t v;
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
	return v;
}

void
arm_init(boot_args *args)
{
	pe_arm_set_periph_base(ARM_EARLY_IO_VIRT);
	pe_arm_set_uart_base(ARM_EARLY_IO_P2V(BCM2835_UART0_BASE));
	serial_init();

	early_printf("\nPiZXNU: XNU 1504 ARM kernel, running at virtual %x\n",
	    (uint32_t)(uintptr_t)&arm_init);
	early_printf("CPU MIDR %x, SCTLR %x\n", read_cpuid(), read_sctlr());
	early_printf("boot_args %x: revision %u version %u\n", (uint32_t)(uintptr_t)args,
	    args->Revision, args->Version);
	early_printf("  virtBase %x physBase %x memSize %x (%u MB)\n", args->virtBase,
	    args->physBase, args->memSize, args->memSize >> 20);
	early_printf("  topOfKernelData %x machineType %x\n", args->topOfKernelData,
	    args->machineType);
	early_printf("  command line \"%s\"\n", args->CommandLine);
	early_printf("Device tree at %x, %u bytes:\n", (uint32_t)(uintptr_t)args->deviceTreeP,
	    args->deviceTreeLength);
	dt_dump_node((const uint8_t *)args->deviceTreeP, 1);

	early_puts("Early boot done; stopping here until osfmk/arm can start Mach.\n");
	early_puts("Heartbeat: ACT LED blinks at 1 Hz.\n");

	/* 1 Hz heartbeat on the ACT LED: the kernel is alive with the MMU on. */
	for (;;) {
		pe_arm_led_set(1);
		pe_arm_delay_us(500000);
		pe_arm_led_set(0);
		pe_arm_delay_us(500000);
	}
}
