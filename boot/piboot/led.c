/*
 * ACT LED status, for boards with no serial adapter attached:
 *   solid on      PiBoot is running, or hung before the kernel started
 *   fast blink    PiBoot panicked (5 Hz)
 *   slow blink    the kernel reached arm_init with the MMU on (1 Hz, set by the kernel)
 */
#include "piboot.h"

#define GPIO(r)		(BCM2835_GPIO_BASE + (r))
#define LED_BIT		(1u << (BCM2835_ACT_LED_GPIO - 32))

void led_init(void)
{
	uint32_t sel = mmio_read(GPIO(GPIO_GPFSEL4));
	sel &= ~(7u << 21);		/* GPIO 47 is bits 21-23 of GPFSEL4 */
	sel |= 1u << 21;		/* output */
	mmio_write(GPIO(GPIO_GPFSEL4), sel);
}

void led_set(int on)
{
	/* Active low. */
	mmio_write(GPIO(on ? GPIO_GPCLR1 : GPIO_GPSET1), LED_BIT);
}

void delay_us(uint32_t us)
{
	uint32_t start = mmio_read(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO);
	while (mmio_read(BCM2835_SYSTIMER_BASE + SYSTIMER_CLO) - start < us)
		;
}

void led_blink_forever(uint32_t on_us, uint32_t off_us)
{
	for (;;) {
		led_set(1);
		delay_us(on_us);
		led_set(0);
		delay_us(off_us);
	}
}
