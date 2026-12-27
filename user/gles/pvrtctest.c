/*
 * PiZXNU: checks on this computer how the engine unpacks PVRTC textures:
 * pictures of random words, of all sizes, against sums of the right pixels.
 * The sums are from when each such picture was the same as what PowerVR's own
 * PVRTDecompress.cpp makes of it. See boot/test-pvrtc.sh.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine/pvrtc.h"

static uint32_t	state = 1;

static uint8_t
any(void)
{
	state = state * 1103515245u + 12345u;
	return (uint8_t)(state >> 16);
}

int
main(void)
{
	static const uint32_t right[2] = { 0xd239a421, 0x955b81a0 };
	unsigned bits, width, height, small, wrong = 0;
	size_t i;

	for (bits = 2; bits <= 4; bits += 2) {
		uint32_t sum = 2166136261u;
		unsigned pictures = 0;

		for (width = 1; width <= 512; width *= 2) {
			for (height = 1; height <= 512; height *= 2) {
				size_t size = pvrtc_size(bits, width, height);
				uint8_t *data = malloc(size);

				for (i = 0; i < size; i++)
					data[i] = any();
				for (small = 0; small < 2; small++) {
					size_t bytes = (size_t)width * height *
					    (small ? 2 : 4);
					uint8_t *out = malloc(bytes);

					if (!pvrtc_unpack(data, bits, width,
					    height, small, out))
						return 1;
					for (i = 0; i < bytes; i++)
						sum = (sum ^ out[i]) *
						    16777619u;
					free(out);
				}
				free(data);
				pictures++;
			}
		}
		printf("PVRTC with %u bits: %u pictures, sum %08x: %s\n", bits,
		    pictures, sum, sum == right[bits / 2 - 1] ? "ok" : "WRONG");
		wrong += sum != right[bits / 2 - 1];
	}
	return wrong != 0;
}
