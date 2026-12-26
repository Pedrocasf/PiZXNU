/*
 * PiZXNU: network packets between the Pi and a PC, over the console.
 *
 * The Pi Zero has no network hardware, only the USB cable that carries its
 * console. tools/piload --net at the other end stands for a router.
 *
 *   PE_ARM_INPUT_ESCAPE l SSSSSSSS	the PC's network is up (1) or down (0);
 *					repeated every 2 seconds while up
 *   PE_ARM_INPUT_ESCAPE n LL <L bytes> CC
 *					an Ethernet frame, in both directions
 *
 * S is in hexadecimal. LL is the frame's length and CC the lower half of its
 * CRC-32 (that of zlib), two bytes each, the low one first. The Pi sends
 * frames only while the PC's network is up, so that a plain terminal never
 * sees one, and never breaks one up with other output.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#ifndef _PEXPERT_ARM_CONSOLE_NET_H
#define _PEXPERT_ARM_CONSOLE_NET_H

#include <stdint.h>

#define PE_ARM_NET_FRAME_MAX	1514u
#define PE_ARM_NET_FRAME_MIN	14u

/* All are called with interrupts off, mostly in an interrupt. */
typedef struct pe_arm_net_handler {
	void	(*link)(void *context, int up);
	void	(*frame)(void *context, const uint8_t *frame, uint32_t length);
	void	(*room)(void *context);	/* after pe_arm_net_send() returned 0 */
} pe_arm_net_handler_t;

#ifdef __cplusplus
extern "C" {
#endif
/* The handler must stay valid. Tells it at once if the network is up. */
void	pe_arm_set_net_handler(const pe_arm_net_handler_t *handler,
	    void *context);
/* Returns 1, or 0 if there is no room now; never waits for the USB host. */
int	pe_arm_net_send(const uint8_t *frame, uint32_t length);
#ifdef __cplusplus
}
#endif

#endif
