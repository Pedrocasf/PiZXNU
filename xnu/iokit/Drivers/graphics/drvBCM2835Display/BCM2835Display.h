/*
 * PiZXNU: turning the display's picture, for apps in landscape.
 *
 * iOS always draws for a screen that stands upright, so such an app lies on
 * its side. Our screen can't be turned; its picture can.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#ifndef _BCM2835_DISPLAY_H
#define _BCM2835_DISPLAY_H

#include <stdint.h>

/* Quarter turns clockwise, 0 to 3, or as the app in front is. */
#define DISPLAY_TURN_AUTOMATIC	4u

/* Both may wait, for a lock and for the picture to be drawn. */
extern "C" void	bcm2835_display_set_turn(uint32_t turn);
/* What iOS says: 1 upright, 2 upside down, 3 and 4 landscape. */
extern "C" void	bcm2835_display_app_turned(uint32_t orientation);

#endif
