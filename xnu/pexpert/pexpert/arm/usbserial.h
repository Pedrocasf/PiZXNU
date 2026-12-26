/*
 * PiZXNU: polled USB serial console (CDC-ACM device) on the BCM2835's
 * DesignWare OTG controller, the Pi Zero's micro-USB "USB" port.
 *
 * Self-contained (no xnu dependencies) so that PiBoot can build the same
 * source. Nothing here blocks except usbser_init(), which takes about 30 ms.
 * The host only gets data while somebody calls usbser_poll() often (every
 * millisecond or so is plenty).
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#ifndef _PEXPERT_ARM_USBSERIAL_H_
#define _PEXPERT_ARM_USBSERIAL_H_

#include <stdint.h>

enum usbser_state {
	USBSER_OFF = 0,		/* not initialised, or the controller didn't respond */
	USBSER_WAITING,		/* device mode, waiting for the host to reset us */
	USBSER_ATTACHED,	/* host reset us; enumeration under way */
	USBSER_CONFIGURED,	/* host selected our configuration: COM port exists */
	USBSER_OPEN		/* a program on the host has the port open (DTR set) */
};

/*
 * usb_base: address the controller's registers are mapped at.
 * timer_clo: address of the BCM2835 system timer's 1 MHz counter (CLO).
 * Returns 0 on success or a USBSER_ERR_* code; usbser_strerror() explains it.
 */
#define USBSER_ERR_NO_CORE	(-1)	/* GSNPSID isn't a Synopsys OTG core */
#define USBSER_ERR_RESET	(-2)	/* core soft reset didn't complete */
#define USBSER_ERR_HOST_MODE	(-3)	/* forcing device mode didn't take */
int  usbser_init(uintptr_t usb_base, uintptr_t timer_clo);
const char *usbser_strerror(int err);
void usbser_poll(void);
/* Queue a byte for the host. Never blocks; drops the byte if the buffer is full. */
void usbser_putc(char c);
/* A byte the host sent, or -1. */
int  usbser_getc(void);
/* Up to len bytes the host sent; returns how many. Host -> Pi is lossless. */
uint32_t usbser_read(uint8_t *buf, uint32_t len);
/*
 * Sends what is still queued (for up to drain_timeout_us), then disconnects
 * from the bus for 0.5 s, so the host notices and the next stage can bring
 * the controller up afresh.
 */
void usbser_shutdown(uint32_t drain_timeout_us);
enum usbser_state usbser_state(void);
/* Bytes queued but not yet taken by the host. */
uint32_t usbser_pending(void);
/* How many bytes can be queued. */
uint32_t usbser_room(void);
/* Queue len bytes, all or none: returns 1, or 0 if there is no room. */
int usbser_write(const uint8_t *buf, uint32_t len);
/*
 * Have the controller raise its interrupt when usbser_poll() has something to
 * do. The caller enables it in the interrupt controller, and polls in it.
 */
void usbser_enable_interrupts(void);

/* For PiBoot's USB diagnostics (boot/piboot/usbdiag.c). */
#define USBSER_GOTGCTL_BSESVLD	(1u << 19)	/* the core senses VBUS */
struct usbser_debug {
	uint32_t bus_resets, setups, suspends;	/* since usbser_init() */
	uint32_t gotgctl, gusbcfg, gintsts, dcfg, dctl, dsts;
};
void usbser_get_debug(struct usbser_debug *d);
/* Set before usbser_init(). */
#define USBSER_Q_FORCE_SESSION	1u	/* override the core's VBUS sensing */
#define USBSER_Q_NO_TERMSEL	2u	/* clear GUSBCFG.TermSelDLPulse */
extern uint32_t usbser_quirks;

#endif /* _PEXPERT_ARM_USBSERIAL_H_ */
