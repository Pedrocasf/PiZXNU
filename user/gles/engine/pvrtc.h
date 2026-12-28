/* PiZXNU: PVRTC 1 textures as plain pixels. See pvrtc.c. */
#include <stdbool.h>
#include <stddef.h>

/* The bytes of a picture, for 4 or 2 bits a pixel. */
size_t	pvrtc_size(unsigned bits, unsigned width, unsigned height);

/*
 * Unpacks a picture, whose sides are powers of two, into rows without gaps:
 * R, G, B, A bytes, or 16 bits of 5:6:5 if small. False without memory.
 */
bool	pvrtc_unpack(const void *data, unsigned bits, unsigned width,
	    unsigned height, bool small, void *pixels);
