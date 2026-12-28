/*
 * PiZXNU: touches, buttons, the time and the screen's turn, sent by a PC over the console.
 *
 * A command is PE_ARM_INPUT_ESCAPE, a letter and hexadecimal digits:
 *   t XXXX YYYY	the finger is on the screen, there
 *   u XXXX YYYY	and has been lifted, there
 *   k UUUU D		the button with HID consumer usage U is down (1) or up (0)
 *   h UUUU D		the same for a key of a keyboard (HID keyboard usage);
 *			h 0000 0 unplugs the keyboard
 *   c SSSSSSSS		it is S seconds since 1970, UTC
 *   r T		turn the screen T quarters clockwise, 0 to 3, or (4)
 *			as the app in front is, which it does by itself
 * without the spaces. X and Y run from 0 to ffff over the screen. A command
 * fits the UART's 16-byte FIFO. pexpert/arm/console_net.h has two more, for
 * the network, and pexpert/arm/console_screen.h one for the picture.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#ifndef _PEXPERT_ARM_CONSOLE_INPUT_H
#define _PEXPERT_ARM_CONSOLE_INPUT_H

#include <stdint.h>

#define PE_ARM_INPUT_ESCAPE	0x10	/* Ctrl-P */

#define PE_ARM_INPUT_TOUCH	1
#define PE_ARM_INPUT_KEY	2
#define PE_ARM_INPUT_CLOCK	3
#define PE_ARM_INPUT_KEYBOARD	4
#define PE_ARM_INPUT_TURN	5

typedef struct pe_arm_input {
	uint8_t		kind;
	uint8_t		down;
	uint16_t	usage;		/* of a button or key; or the turn */
	uint32_t	x, y;		/* of a touch: 16.16 fixed point, 0 to 1 */
	uint32_t	seconds;	/* of the clock */
} pe_arm_input_t;

/* Called with interrupts off. */
typedef void (*pe_arm_input_handler_t)(void *, const pe_arm_input_t *);

#ifdef __cplusplus
extern "C" {
#endif
void	pe_arm_set_input_handler(pe_arm_input_handler_t handler, void *context);
#ifdef __cplusplus
}
#endif

#endif
