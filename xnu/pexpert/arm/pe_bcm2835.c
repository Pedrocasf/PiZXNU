/*
 * PiZXNU: small BCM2835 helpers for bring-up: the ACT LED (status without a
 * serial adapter) and a microsecond delay on the 1 MHz system timer.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#include <stdint.h>
#include <pexpert/arm/bcm2835.h>

void pe_arm_set_periph_base(uintptr_t vaddr);
void pe_arm_led_set(int on);
void pe_arm_delay_us(uint32_t us);
uint32_t pe_arm_now_us(void);
void pe_arm_reset(void) __attribute__((noreturn));

static uintptr_t periph_base;	/* virtual address of BCM2835_PERIPH_BASE */

/* BCM2835 peripheral reads can be reordered across peripherals; see bcm2835.h users. */
static inline void
dmb(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 5" :: "r"(0) : "memory");
}

static inline volatile uint32_t *
reg(uint32_t phys)
{
	return (volatile uint32_t *)(periph_base + (phys - BCM2835_PERIPH_BASE));
}

void
pe_arm_set_periph_base(uintptr_t vaddr)
{
	periph_base = vaddr;
}

void
pe_arm_led_set(int on)
{
	if (periph_base == 0)
		return;
	dmb();
	/* GPIO 47 is active low; PiBoot already made it an output. */
	*reg(BCM2835_GPIO_BASE + (on ? GPIO_GPCLR1 : GPIO_GPSET1)) =
	    1u << (BCM2835_ACT_LED_GPIO - 32);
	dmb();
}

void
pe_arm_delay_us(uint32_t us)
{
	if (periph_base == 0)
		return;
	dmb();
	volatile uint32_t *clo = reg(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO);
	uint32_t start = *clo;
	while (*clo - start < us)
		;
	dmb();
}

/* The 1 MHz system timer's low word. */
uint32_t
pe_arm_now_us(void)
{
	if (periph_base == 0)
		return 0;
	dmb();
	uint32_t t = *reg(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO);
	dmb();
	return t;
}

/* Full board reset through the power manager watchdog (about 150 us). */
void
pe_arm_reset(void)
{
	dmb();
	*reg(BCM2835_PM_BASE + PM_WDOG) = PM_PASSWORD | 10;
	uint32_t rstc = *reg(BCM2835_PM_BASE + PM_RSTC);
	*reg(BCM2835_PM_BASE + PM_RSTC) = PM_PASSWORD | (rstc & ~PM_RSTC_WRCFG_MASK) |
	    PM_RSTC_WRCFG_FULL;
	dmb();
	for (;;)
		__asm__ volatile("mcr p15, 0, %0, c7, c0, 4" :: "r"(0));	/* wait for interrupt */
}
