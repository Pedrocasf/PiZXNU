/*
 * PiZXNU: Broadcom BCM2835 (Raspberry Pi Zero / Zero W) register map.
 * Physical addresses, as the ARM sees them.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#ifndef _PEXPERT_ARM_BCM2835_H_
#define _PEXPERT_ARM_BCM2835_H_

#define BCM2835_PERIPH_BASE	0x20000000u
#define BCM2835_PERIPH_SIZE	0x01000000u

#define BCM2835_SYSTIMER_BASE	(BCM2835_PERIPH_BASE + 0x003000)
#define BCM2835_IRQ_BASE	(BCM2835_PERIPH_BASE + 0x00B200)
#define BCM2835_MBOX_BASE	(BCM2835_PERIPH_BASE + 0x00B880)
#define BCM2835_GPIO_BASE	(BCM2835_PERIPH_BASE + 0x200000)
#define BCM2835_UART0_BASE	(BCM2835_PERIPH_BASE + 0x201000)	/* PL011 */
#define BCM2835_EMMC_BASE	(BCM2835_PERIPH_BASE + 0x300000)
#define BCM2835_HVS_BASE	(BCM2835_PERIPH_BASE + 0x400000)	/* display scaler */
#define BCM2835_USB_BASE	(BCM2835_PERIPH_BASE + 0x980000)	/* DWC OTG */

/* PL011 registers (offsets) */
#define PL011_DR		0x00
#define PL011_FR		0x18
#define PL011_DR_ERRORS		0xF00u	/* overrun, break, parity, framing */
#define PL011_IBRD		0x24
#define PL011_FBRD		0x28
#define PL011_LCRH		0x2C
#define PL011_CR		0x30
#define PL011_IMSC		0x38
#define PL011_ICR		0x44
#define PL011_INT_RX		(1u << 4)
#define PL011_INT_RT		(1u << 6)	/* waiting, but fewer than its level */
#define PL011_FR_TXFF		(1u << 5)
#define PL011_FR_RXFE		(1u << 4)
#define PL011_FR_BUSY		(1u << 3)
#define PL011_LCRH_FEN		(1u << 4)
#define PL011_LCRH_WLEN8	(3u << 5)
#define PL011_CR_UARTEN		(1u << 0)
#define PL011_CR_TXE		(1u << 8)
#define PL011_CR_RXE		(1u << 9)

/* GPIO (offsets) */
#define GPIO_GPFSEL1		0x04
#define GPIO_GPFSEL3		0x0C
#define GPIO_GPFSEL4		0x10
#define GPIO_GPSET1		0x20
#define GPIO_GPCLR1		0x2C
#define GPIO_GPPUD		0x94
#define GPIO_GPPUDCLK0		0x98

/* Green ACT LED on the Pi Zero / Zero W: GPIO 47, lit when driven low. */
#define BCM2835_ACT_LED_GPIO	47

/* Power manager watchdog: used to reset the board. */
#define BCM2835_PM_BASE		(BCM2835_PERIPH_BASE + 0x100000)
#define PM_RSTC			0x1C
#define PM_WDOG			0x24
#define PM_USB			0x5C
#define PM_USB_CTRLEN		(1u << 0)	/* enables the USB block */
#define PM_PASSWORD		0x5A000000u
#define PM_RSTC_WRCFG_MASK	0x00000030u
#define PM_RSTC_WRCFG_FULL	0x00000020u

/*
 * Host tools (tools/piload) send this on a console to ask a running PiZXNU
 * kernel to reset the board, so that PiBoot's load window opens again.
 */
#define PIZXNU_RESET_MAGIC	"PZXR"

/* VideoCore mailbox (offsets) */
#define MBOX_READ		0x00
#define MBOX_STATUS		0x18
#define MBOX_WRITE		0x20
#define MBOX_FULL		0x80000000u
#define MBOX_EMPTY		0x40000000u
#define MBOX_CH_PROP		8

/* System timer (offsets); free-running 1 MHz counter */
#define SYSTIMER_CS		0x00
#define SYSTIMER_CLO		0x04
#define SYSTIMER_CHI		0x08
#define SYSTIMER_C0		0x0C
#define SYSTIMER_C1		0x10
#define SYSTIMER_C2		0x14
#define SYSTIMER_C3		0x18
#define SYSTIMER_CS_M0		(1u << 0)
#define SYSTIMER_CS_M1		(1u << 1)
#define SYSTIMER_CS_M2		(1u << 2)
#define SYSTIMER_CS_M3		(1u << 3)
#define BCM2835_SYSTIMER_HZ	1000000u

/*
 * ARM interrupt controller (offsets from BCM2835_IRQ_BASE). The system
 * timer's four compare matches are GPU interrupts 0-3, in PENDING1.
 */
#define ARMCTRL_IRQ_PENDING_BASIC	0x00
#define ARMCTRL_IRQ_PENDING1		0x04
#define ARMCTRL_IRQ_PENDING2		0x08
#define ARMCTRL_IRQ_FIQ_CONTROL		0x0C
#define ARMCTRL_IRQ_ENABLE1		0x10
#define ARMCTRL_IRQ_ENABLE2		0x14
#define ARMCTRL_IRQ_ENABLE_BASIC	0x18
#define ARMCTRL_IRQ_DISABLE1		0x1C
#define ARMCTRL_IRQ_DISABLE2		0x20
#define ARMCTRL_IRQ_DISABLE_BASIC	0x24

/* GPU interrupt lines (bits in IRQ_PENDING1) used so far. */
#define BCM2835_IRQ_SYSTIMER0		(1u << 0)
#define BCM2835_IRQ_SYSTIMER1		(1u << 1)
#define BCM2835_IRQ_SYSTIMER2		(1u << 2)
#define BCM2835_IRQ_SYSTIMER3		(1u << 3)
#define BCM2835_IRQ_USB			(1u << 9)	/* GPU IRQ 9 */
#define BCM2835_IRQ_V3D			(1u << 10)	/* the 3D unit */
#define BCM2835_IRQ2_UART0		(1u << 25)	/* GPU IRQ 57, in PENDING2 */
#define BCM2835_IRQ2_EMMC		(1u << 30)	/* GPU IRQ 62: the SD card */

#endif /* _PEXPERT_ARM_BCM2835_H_ */
