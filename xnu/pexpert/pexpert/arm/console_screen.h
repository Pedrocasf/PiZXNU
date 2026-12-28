/*
 * PiZXNU: the screen's picture, sent to a PC over the console.
 *
 *   PE_ARM_INPUT_ESCAPE s SSSSSSSS	the PC wants the picture (1) or no longer
 *					(0); repeated every 2 seconds while it
 *					does. 2: send all of it again
 *   PE_ARM_INPUT_ESCAPE s LL <L bytes> CC
 *					part of the picture, from the Pi
 *
 * S is in hexadecimal; LL and CC are as in pexpert/arm/console_net.h. The L
 * bytes are the number of tiles N (plus 0x8000 if more parts of the same
 * picture follow: show it when they are here, plus 0x1000 for each quarter turn
 * clockwise with which to show it: for apps in landscape), N tile numbers, and the tiles' pixels as
 * one raw deflate stream, numbers of two bytes each, the low one first. Tile T
 * is 16x16 pixels at column T % 20 and row T / 20, a row after the other; a
 * pixel has 5 bits of red (the upper ones), 6 of green and 5 of blue.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#ifndef _PEXPERT_ARM_CONSOLE_SCREEN_H
#define _PEXPERT_ARM_CONSOLE_SCREEN_H

#include <stdint.h>

#define PE_ARM_SCREEN_TILES	32u	/* at most, in one part */
#define PE_ARM_SCREEN_MORE	0x8000u
#define PE_ARM_SCREEN_TURN	12	/* where the 2 bits of the turn are */
#define PE_ARM_SCREEN_MAX	17000u	/* the largest L */

/*
 * Called with interrupts off, each time the PC says so: 0, 1, or 2 if all of
 * the picture is needed.
 */
typedef void (*pe_arm_screen_handler_t)(void *context, int wanted);

#ifdef __cplusplus
extern "C" {
#endif
void	pe_arm_set_screen_handler(pe_arm_screen_handler_t handler,
	    void *context);
/*
 * Returns 1, or 0 if too much is waiting to go out already, so that the
 * picture never holds up the network for long. Never waits for the USB host.
 */
int	pe_arm_screen_send(const uint8_t *data, uint32_t length);
#ifdef __cplusplus
}
#endif

#endif
