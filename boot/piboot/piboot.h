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

static inline uint32_t mmio_read(uint32_t addr) { return *(volatile uint32_t *)addr; }
static inline void mmio_write(uint32_t addr, uint32_t v) { *(volatile uint32_t *)addr = v; }

/* lib.c */
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
char *strlcpy_(char *dst, const char *src, size_t n);
void printf(const char *fmt, ...);
void panic(const char *fmt, ...) __attribute__((noreturn));

/* uart.c */
void uart_init(void);
void uart_putc(char c);

/* mbox.c */
int mbox_get_arm_memory(uint32_t *base, uint32_t *size);
int mbox_get_board_revision(uint32_t *rev);

/* macho.c */
struct loaded_kernel {
	uint32_t entry_phys;	/* physical address of __start */
	uint32_t phys_end;	/* physical end of the highest segment */
};
int macho_load(const void *image, size_t size, uint32_t virt_base, uint32_t phys_base,
	       struct loaded_kernel *out);

/* devtree.c */
uint32_t devtree_build(void *buf, uint32_t buflen, uint32_t mem_base, uint32_t mem_size,
		       uint32_t board_rev);

/* start.S */
void piboot_jump(uint32_t entry, uint32_t boot_args_phys) __attribute__((noreturn));

#endif
