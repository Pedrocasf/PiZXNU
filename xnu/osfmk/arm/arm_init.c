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
#include <pexpert/arm/usbserial.h>
#include <arm/early_io.h>

#ifndef PIZXNU_EARLY_KERNEL
#include <mach/mach_types.h>
#include <kern/thread.h>
#include <kern/processor.h>
#include <kern/machine.h>
#include <kern/misc_protos.h>
#include <kern/debug.h>
#include <kern/startup.h>
#include <pexpert/pexpert.h>
#include <arm/pmap.h>
#include <arm/trap.h>
#include <arm/machine_cpu.h>
#include <machine/machine_routines.h>

void machine_conf(void);
void machine_startup(void);

/*
 * The ARM equivalent of i386_init()/ppc_init(): bring the platform up, turn
 * on the real vm/pmap tables, and hand over to machine_startup() ->
 * kernel_bootstrap() -> load_context() to start the first Mach thread.
 *
 * thread_bootstrap() installs init_thread as current_thread before
 * arm_vm_init() because the pmap lock's preemption accounting lives in the
 * thread; machine_set_current_thread() points it at cpu_data_master.
 */
static void
arm_mach_init(boot_args *args)
{
	kprintf("PiZXNU: starting Mach\n");

	cpu_bootstrap();
	PE_init_platform(FALSE, args);

	printf_init();
	panic_init();
	PE_init_kprintf(FALSE);
	PE_init_printf(FALSE);

	thread_bootstrap();
	processor_bootstrap();
	cpu_init();

	arm_vm_init(args);
	arm_exception_init();

	PE_init_platform(TRUE, args);
	PE_create_console();

	machine_startup();
	/*NOTREACHED*/
}
#endif

void arm_init(boot_args *args) __attribute__((noreturn));

extern void pe_arm_set_uart_base(uintptr_t vaddr);
extern int  serial_init(void);
extern void serial_putc(char c);
extern int  serial_getc(void);
extern void pe_arm_set_periph_base(uintptr_t vaddr);
extern void pe_arm_led_set(int on);
extern void pe_arm_delay_us(uint32_t us);
extern uint32_t pe_arm_now_us(void);
extern void pe_arm_reset(void) __attribute__((noreturn));

/* Console output goes to the PL011 and to the USB serial console. */
static void
cons_putc(char c)
{
	serial_putc(c);
	usbser_putc(c);
}

/*
 * Tiny formatted output for the bring-up console, until osfmk's printf and
 * kprintf are linked in. ARMv6 has no divide instruction, so no division here.
 */
static void
early_puts(const char *s)
{
	for (; *s; s++) {
		if (*s == '\n')
			cons_putc('\r');
		cons_putc(*s);
	}
}

static void
early_hex(uint32_t v)
{
	static const char digits[] = "0123456789abcdef";
	early_puts("0x");
	for (int shift = 28; shift >= 0; shift -= 4)
		cons_putc(digits[(v >> shift) & 0xf]);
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
			cons_putc(d);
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
				cons_putc('\r');
			cons_putc(*fmt);
			continue;
		}
		switch (*++fmt) {
		case 'x': early_hex(va_arg(ap, uint32_t)); break;
		case 'u': early_dec(va_arg(ap, uint32_t)); break;
		case 's': early_puts(va_arg(ap, const char *)); break;
		default: cons_putc('?'); break;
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

static int
name_is(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == 0 && *b == 0;
}

/* Skips one node (and its subtree), returning the address after it. */
static const uint8_t *
dt_skip_node(const uint8_t *p)
{
	const uint32_t *hdr = (const uint32_t *)p;
	uint32_t nprops = hdr[0], nkids = hdr[1];
	p += 8;
	for (uint32_t i = 0; i < nprops; i++)
		p += 36 + (((*(const uint32_t *)(p + 32) & 0x7fffffff) + 3) & ~3u);
	for (uint32_t i = 0; i < nkids; i++)
		p = dt_skip_node(p);
	return p;
}

/* Finds property prop of the root's child named node. */
static const void *
dt_child_prop(const uint8_t *root, const char *node, const char *prop, uint32_t *len)
{
	const uint32_t *hdr = (const uint32_t *)root;
	uint32_t nprops = hdr[0], nkids = hdr[1];
	const uint8_t *p = root + 8;
	for (uint32_t i = 0; i < nprops; i++)
		p += 36 + (((*(const uint32_t *)(p + 32) & 0x7fffffff) + 3) & ~3u);
	for (uint32_t k = 0; k < nkids; k++) {
		const uint32_t *khdr = (const uint32_t *)p;
		const uint8_t *q = p + 8;
		const void *found = 0;
		uint32_t found_len = 0;
		int match = 0;
		for (uint32_t i = 0; i < khdr[0]; i++) {
			const char *pname = (const char *)q;
			uint32_t plen = *(const uint32_t *)(q + 32) & 0x7fffffff;
			if (name_is(pname, "name") && name_is((const char *)(q + 36), node))
				match = 1;
			if (name_is(pname, prop)) {
				found = q + 36;
				found_len = plen;
			}
			q += 36 + ((plen + 3) & ~3u);
		}
		if (match) {
			*len = found_len;
			return found;
		}
		p = dt_skip_node(p);
	}
	return 0;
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

	/*
	 * USB serial console on the OTG port. PiBoot powered the controller.
	 * Output is buffered until the host enumerates us and opens the port,
	 * so start with PiBoot's own log (the UART has already shown it).
	 */
	int usb_err = usbser_init(ARM_EARLY_IO_P2V(BCM2835_USB_BASE),
	    ARM_EARLY_IO_P2V(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO));
	int usb_ok = usb_err == 0;
	if (usb_ok) {
		uint32_t log_len = 0;
		const char *log = dt_child_prop((const uint8_t *)args->deviceTreeP, "chosen",
		    "piboot-log", &log_len);
		for (uint32_t i = 0; log && i < log_len; i++)
			usbser_putc(log[i]);
	}

	early_printf("\nPiZXNU: XNU 1504 ARM kernel, running at virtual %x\n",
	    (uint32_t)(uintptr_t)&arm_init);
	early_printf("CPU MIDR %x, SCTLR %x\n", read_cpuid(), read_sctlr());
	early_printf("USB serial console: %s\n", usb_ok ? "waiting for host" : usbser_strerror(usb_err));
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

#ifdef PIZXNU_EARLY_KERNEL
	{
		/* osfmk/arm/atomic.c, checked by atomic_test.c (early kernel only). */
		extern int arm_atomic_selftest(unsigned int *failed);
		unsigned int failed;
		int checks = arm_atomic_selftest(&failed);

		if (failed)
			early_printf("atomics self-test: FAILED check %u of %u\n", failed, checks);
		else
			early_printf("atomics self-test: ok (%u checks)\n", checks);
	}
	{
		/* What osfmk/arm/pmap.c relies on (mmu_test.c, early kernel only). */
		extern int arm_mmu_selftest(uint32_t virt_base, uint32_t phys_base,
		    uint32_t *bootpt, unsigned int *failed);
		extern uint32_t arm_bootpt[];
		unsigned int failed;
		int checks = arm_mmu_selftest(args->virtBase, args->physBase, arm_bootpt, &failed);

		if (failed)
		{
			extern uint32_t mmu_selftest_status;
			early_printf("mmu self-test: FAILED check %u of %u (status %x)\n",
			    failed, checks, mmu_selftest_status);
		}
		else {
			extern int mmu_selftest_xn;
			early_printf("mmu self-test: ok (%u checks); XN %s\n", checks,
			    mmu_selftest_xn ? "enforced" : "not enforced (QEMU?)");
		}
	}
	{
		/* Compiler run-time and string routines (crt_test.c, early kernel only). */
		extern int arm_crt_selftest(unsigned int *failed);
		unsigned int failed;
		int checks = arm_crt_selftest(&failed);

		if (failed)
			early_printf("crt/string self-test: FAILED check %u of %u\n", failed, checks);
		else
			early_printf("crt/string self-test: ok (%u checks)\n", checks);
	}
	{
		/* BCM2835 system timer and interrupt controller (timer_test.c). */
		extern int arm_timer_selftest(unsigned int *failed);
		unsigned int failed;
		int checks = arm_timer_selftest(&failed);

		if (failed)
			early_printf("timer/irq self-test: FAILED check %u of %u\n", failed, checks);
		else
			early_printf("timer/irq self-test: ok (%u checks)\n", checks);
	}
#endif

#ifndef PIZXNU_EARLY_KERNEL
	arm_mach_init(args);
	/*NOTREACHED*/
#else
	early_puts("Early boot done; stopping here until osfmk/arm can start Mach.\n");
	early_puts("Heartbeat: ACT LED blinks at 1 Hz; twice a second once a USB host configures us.\n");
	early_puts("Type here: characters echo back.\n");

	/*
	 * Main loop until Mach starts: service the USB console, echo input from
	 * either console, and drive the LED:
	 *   1 Hz single blink   running, no USB host yet
	 *   1 Hz double blink   a USB host has configured the serial device
	 */
	uint32_t period_start = pe_arm_now_us();
	enum usbser_state last = usbser_state();
	static const char reset_magic[] = PIZXNU_RESET_MAGIC;
	unsigned reset_match = 0;
	for (;;) {
		usbser_poll();

		enum usbser_state st = usbser_state();
		if (st != last) {
			if (st == USBSER_OPEN)
				early_puts("[usb] port opened on the host\n");
			last = st;
		}

		int c = usbser_getc();
		if (c < 0)
			c = serial_getc();
		if (c >= 0) {
			/* tools/piload asks for a reset to reach PiBoot's load window. */
			reset_match = (c == reset_magic[reset_match]) ? reset_match + 1 :
			    (c == reset_magic[0]);
			if (reset_match == sizeof(reset_magic) - 1) {
				early_puts("\n[piload] reset requested, rebooting into PiBoot\n");
				usbser_shutdown(200000);
				pe_arm_reset();
			}
			if (c == '\r')
				early_puts("\n");
			else
				cons_putc((char)c);
		}

		uint32_t t = pe_arm_now_us() - period_start;
		if (t >= 1000000) {
			period_start += 1000000;
			t -= 1000000;
		}
		int on = st >= USBSER_CONFIGURED ?
		    (t < 100000 || (t >= 250000 && t < 350000)) : (t < 500000);
		pe_arm_led_set(on);
	}
#endif
}
