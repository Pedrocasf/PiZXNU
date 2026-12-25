#ifndef PIBOOT_H
#define PIBOOT_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#include <pexpert/arm/bcm2835.h>
#include <pexpert/arm/boot.h>

#define PAGE_SIZE	4096u
#define round_page(x)	(((x) + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1))

/* Where the kernel's RAM window starts; virtBase (0xC0000000) maps here. */
#define KERNEL_PHYS_BASE	0x01000000u

/*
 * The BCM2835 can return peripheral reads out of order across different
 * peripherals; its datasheet asks for a barrier around each switch. PiBoot
 * is not hot, so every access gets one.
 */
static inline void dmb(void) { __asm__ volatile("mcr p15, 0, %0, c7, c10, 5" :: "r"(0) : "memory"); }
static inline uint32_t mmio_read(uint32_t addr)
{
	dmb();
	uint32_t v = *(volatile uint32_t *)addr;
	dmb();
	return v;
}
static inline void mmio_write(uint32_t addr, uint32_t v)
{
	dmb();
	*(volatile uint32_t *)addr = v;
	dmb();
}

/* lib.c */
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
char *strlcpy_(char *dst, const char *src, size_t n);
char *strlcat_(char *dst, const char *src, size_t n);
void printf(const char *fmt, ...);
void panic(const char *fmt, ...) __attribute__((noreturn));

/* uart.c */
void uart_init(void);
void uart_putc(char c);
int uart_getc(void);
void board_reset(void) __attribute__((noreturn));

/* led.c: ACT LED status and system-timer delays */
void led_init(void);
void led_set(int on);
void delay_us(uint32_t us);
void led_blink_forever(uint32_t on_us, uint32_t off_us) __attribute__((noreturn));

/* mbox.c */
int mbox_get_arm_memory(uint32_t *base, uint32_t *size);
int mbox_get_board_revision(uint32_t *rev);
int mbox_power_on(uint32_t device);
int mbox_power_off(uint32_t device);
#define MBOX_POWER_USB	3

/* lib.c: everything printf() writes is also kept here, for the kernel and USB. */
#define PIBOOT_LOG_SIZE	8192
extern char piboot_log[PIBOOT_LOG_SIZE];
extern uint32_t piboot_log_len;

/* main.c: set once the USB block is powered, so panic() may use it. */
extern int usb_powered;
/* lib.c: set once the USB console is up; printf() then mirrors to it. */
extern int usb_up;
void console_usb_start(void);

/* loader.c */
struct loaded_image {
	uint32_t type;		/* 0: Mach-O kernel, 1: PiBoot image */
	const uint8_t *data;
	uint32_t len;
};
int loader_window(uint32_t wait_us, uint32_t staging, uint32_t staging_size,
		  struct loaded_image *out);

/* Called from the open load window instead of flickering the LED, if set. */
extern void (*loader_tick)(void);

/* usbdiag.c: a load window that never closes, reporting USB progress on the LED */
void usb_diag_window(uint32_t staging, uint32_t staging_size, struct loaded_image *out);

/* macho.c */
struct loaded_kernel {
	uint32_t entry_phys;	/* physical address of __start */
	uint32_t phys_end;	/* physical end of the highest segment */
};
int macho_load(const void *image, size_t size, uint32_t virt_base, uint32_t phys_base,
	       uint32_t phys_limit, struct loaded_kernel *out);

/* devtree.c */
uint32_t devtree_build(void *buf, uint32_t buflen, uint32_t mem_base, uint32_t mem_size,
		       uint32_t board_rev, uint32_t ramdisk_phys,
		       uint32_t ramdisk_size, const char *log, uint32_t log_len,
		       const char *cmd);

/* start.S */
void piboot_jump(uint32_t entry, uint32_t boot_args_phys) __attribute__((noreturn));
/* Starts another PiBoot image at addr with the firmware's r0-r2. */
void piboot_chain(uint32_t addr, uint32_t r0, uint32_t r1, uint32_t r2) __attribute__((noreturn));

#endif
