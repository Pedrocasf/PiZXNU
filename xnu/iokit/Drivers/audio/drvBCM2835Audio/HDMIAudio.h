/*
 * PiZXNU: the BCM2835's sound output, over HDMI.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#ifndef _HDMI_AUDIO_H_
#define _HDMI_AUDIO_H_

#include <stdint.h>

#define SOUND_RATE	44100u		/* frames (left and right) a second */

/*
 * Where there is no HDMI sound (QEMU, or a screen without it) all of this
 * still works, by the clock, and nothing is heard.
 *
 * Only one caller at a time.
 */
bool		hdmi_audio_init(void);		/* once, in a thread */
bool		hdmi_audio_start(void);
void		hdmi_audio_stop(void);

/* How many frames have left since the start; ask at least 10 times a second. */
uint64_t	hdmi_audio_position(void);

/*
 * Hands over the frames from number "at" on: signed 16 bits, left and right.
 * No more than hdmi_audio_room() past the position.
 */
void		hdmi_audio_write(uint64_t at, const int16_t *samples,
		    uint32_t frames);
uint32_t	hdmi_audio_room(void);

#endif
