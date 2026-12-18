/*
 * PiZXNU: the fixed virtual window start.s maps over the BCM2835 peripherals
 * so the console works before pmap and ml_io_map exist.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#ifndef _ARM_EARLY_IO_H_
#define _ARM_EARLY_IO_H_

#define ARM_EARLY_IO_PHYS	0x20000000	/* BCM2835_PERIPH_BASE */
#define ARM_EARLY_IO_VIRT	0xF0000000
#define ARM_EARLY_IO_SIZE	0x01000000

#define ARM_EARLY_IO_P2V(pa)	((pa) - ARM_EARLY_IO_PHYS + ARM_EARLY_IO_VIRT)

#endif /* _ARM_EARLY_IO_H_ */
