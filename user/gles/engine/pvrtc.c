/*
 * PiZXNU: PVRTC 1 textures as plain pixels.
 *
 * Most games for iOS have their pictures in this format, which the Pi's 3D
 * unit cannot read. Written from the Khronos Data Format Specification 1.3,
 * chapter 24. A word of 64 bits stands for 4 x 4 pixels, or 8 x 4 with 2 bits
 * each. It has two colours, A and B, for its centre, and for each pixel how
 * much of B it gets. Between the centres the colours change evenly; past an
 * edge the opposite one follows.
 *
 * Two channels are computed at once, each in half of a uint32_t.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "pvrtc.h"

#define HALVES		0x00ff00ffu
#define PUNCH		0x80	/* with a weight: the pixel has no alpha */

/* Both colours of a word: red and blue, alpha twice and green. */
struct colours {
	uint32_t	a_rb, a_ag, b_rb, b_ag;
};

struct picture {
	const uint8_t	*data;
	unsigned	columns, rows;		/* of words */
	unsigned	wide;			/* 1 if words have 8 columns */
};

size_t
pvrtc_size(unsigned bits, unsigned width, unsigned height)
{
	unsigned least = bits == 2 ? 16 : 8;

	return (size_t)(width > least ? width : least) *
	    (height > 8 ? height : 8) * bits / 8;
}

/* The words are in the order of their coordinates' bits, y's first. */
static void
read_word(const struct picture *p, unsigned column, unsigned row,
    uint32_t word[2])
{
	unsigned least = p->columns < p->rows ? p->columns : p->rows;
	unsigned bit, shift = 0, place = 0;

	for (bit = 1; bit < least; bit <<= 1, shift++)
		place |= ((row & bit) | (column & bit) << 1) << shift;
	place |= (column | row) >> shift << (2 * shift);
	memcpy(word, p->data + 8 * (size_t)place, 8);
}

/* 5 bits of each channel, or 1:5:5:5 and 3:4:4:4 as those. */
static void
expand(uint32_t c, uint32_t *rb, uint32_t *ag)
{
	uint32_t r, g, b, a;

	if (c & 0x8000) {
		r = c >> 10 & 31;
		g = c >> 5 & 31;
		b = c & 31;
		a = 15;
	} else {
		r = c >> 8 & 15;
		g = c >> 4 & 15;
		b = c & 15;
		r = r << 1 | r >> 3;
		g = g << 1 | g >> 3;
		b = b << 1 | b >> 3;
		a = c >> 11 & 14;
	}
	*rb = r << 16 | b;
	*ag = a << 17 | g;
}

static void
read_colours(const struct picture *p, unsigned row, struct colours *to)
{
	unsigned i;

	for (i = 0; i < p->columns; i++, to++) {
		uint32_t word[2], a, blue;

		read_word(p, i, row, word);
		a = word[1] & 0xffff;
		expand(a, &to->a_rb, &to->a_ag);
		expand(word[1] >> 16, &to->b_rb, &to->b_ag);
		/* A has one bit less of blue; the lowest is for the weights. */
		if (a & 0x8000)
			blue = (a & 30) | (a >> 4 & 1);
		else
			blue = (a & 14) << 1 | (a >> 2 & 3);
		to->a_rb = (to->a_rb & 0xffff0000) | blue;
	}
}

/* ---- The weights of B, 0 to 8, for a row of pixels ---- */

static void
weights_4(const struct picture *p, unsigned y, uint8_t *to)
{
	static const uint8_t weights[2][4] = {
		{ 0, 3, 5, 8 }, { 0, 4, 4 | PUNCH, 8 }
	};
	unsigned i, k;

	for (i = 0; i < p->columns; i++) {
		uint32_t word[2], bits;
		const uint8_t *w;

		read_word(p, i, y / 4, word);
		w = weights[word[1] & 1];
		bits = word[0] >> (y % 4 * 8);
		for (k = 0; k < 4; k++, bits >>= 2)
			*to++ = w[bits & 3];
	}
}

/*
 * The four rows of a row of words. In some words only every other pixel has a
 * weight; the others get GAP and how to fill it, from pixels that have one.
 */
#define GAP		0x40
#define GAP_ACROSS	(GAP | 1)
#define GAP_DOWN	(GAP | 2)
#define GAP_BOTH	(GAP | 3)

static void
weights_2(const struct picture *p, unsigned row, uint8_t *to)
{
	/* The specification refers to the wrong table; this is the vendor's. */
	static const uint8_t weights[4] = { 0, 3, 5, 8 };
	unsigned width = p->columns * 8, i, x, y;

	for (i = 0; i < p->columns; i++) {
		uint32_t word[2], bits;
		uint8_t gap;

		read_word(p, i, row, word);
		bits = word[0];
		if (!(word[1] & 1)) {
			for (y = 0; y < 4; y++) {
				for (x = 0; x < 8; x++, bits >>= 1)
					to[y * width + i * 8 + x] =
					    bits & 1 ? 8 : 0;
			}
			continue;
		}
		gap = GAP_BOTH;
		if (bits & 1) {
			gap = bits >> 20 & 1 ? GAP_DOWN : GAP_ACROSS;
			/* That bit was of a weight: the other is for both. */
			bits = (bits & ~(1u << 20)) | (bits >> 1 & 1u << 20);
		}
		bits = (bits & ~1u) | (bits >> 1 & 1);
		for (y = 0; y < 4; y++) {
			for (x = 0; x < 8; x++) {
				uint8_t *w = &to[y * width + i * 8 + x];

				if ((x ^ y) & 1) {
					*w = gap;
				} else {
					*w = weights[bits & 3];
					bits >>= 2;
				}
			}
		}
	}
}

/* A row of pixels without gaps, from those of the rows around it. */
static void
fill_gaps(const uint8_t *above, const uint8_t *row, const uint8_t *below,
    unsigned width, uint8_t *to)
{
	unsigned x;

	for (x = 0; x < width; x++) {
		unsigned w = row[x];

		if (w & GAP) {
			unsigned across = row[(x - 1) & (width - 1)] +
			    row[(x + 1) & (width - 1)];
			unsigned down = above[x] + below[x];

			w = w == GAP_ACROSS ? (across + 1) / 2 :
			    w == GAP_DOWN ? (down + 1) / 2 :
			    (across + down + 2) / 4;
		}
		to[x] = (uint8_t)w;
	}
}

/* ---- Pixels ---- */

/* From 5 bits and 4 of a fraction to 8 bits; alpha has twice its value. */
static inline uint32_t
whole_rb(uint32_t c)
{
	return (c >> 1 & HALVES) + (c >> 6 & 0x00070007);
}

static inline uint32_t
whole_ag(uint32_t c)
{
	return (c >> 1 & HALVES) + (c >> 6 & 7) + (c >> 21 << 16);
}

/* A row whose colours lie between these two rows of words. */
static void
unpack_row(const struct picture *p, const struct colours *top,
    const struct colours *bottom, unsigned part, const uint8_t *weights,
    bool small, void *pixels, unsigned width)
{
	unsigned shift = p->wide, across = shift ? 8 : 4;
	/* So that a shift doesn't go from one half into the other. */
	uint32_t mask = shift ? 0x7fff7fff : ~0u;
	unsigned columns = p->columns, column, x = across / 2, k, i;
	uint32_t *big = pixels;
	uint16_t *little = pixels;
	struct colours at, next, step;

#define DOWN(to, i) do {						\
	const struct colours *t = &top[i], *b = &bottom[i];		\
	to.a_rb = t->a_rb * (4 - part) + b->a_rb * part;		\
	to.a_ag = t->a_ag * (4 - part) + b->a_ag * part;		\
	to.b_rb = t->b_rb * (4 - part) + b->b_rb * part;		\
	to.b_ag = t->b_ag * (4 - part) + b->b_ag * part;		\
} while (0)
	DOWN(next, 0);
	for (column = 0; column < columns; column++) {
		struct colours from = next;

		DOWN(next, (column + 1) & (columns - 1));
		/* A step may borrow from the other half; the sum is right. */
#define ACROSS(c) (step.c = next.c - from.c, at.c = from.c * across)
		ACROSS(a_rb);
		ACROSS(a_ag);
		ACROSS(b_rb);
		ACROSS(b_ag);
		for (k = 0; k < across; k++) {
			i = (x + k) & (columns * across - 1);
			if (i < width) {
				uint32_t b = weights[i] & 15, a = 8 - b;
				uint32_t rb, ag;

#define WHOLE(kind, c)	whole_##kind(at.c >> shift & mask)
				rb = (WHOLE(rb, a_rb) * a +
				    WHOLE(rb, b_rb) * b) >> 3 & HALVES;
				ag = (WHOLE(ag, a_ag) * a +
				    WHOLE(ag, b_ag) * b) >> 3 & HALVES;
				if (small) {
					little[i] = (uint16_t)
					    ((rb >> 19 & 31) << 11 |
					    (ag >> 2 & 63) << 5 |
					    (rb >> 3 & 31));
				} else {
					if (weights[i] & PUNCH)
						ag &= 0xffff;
					/* R, G, B, A from the lowest byte */
					big[i] = ag << 8 | rb >> 16 |
					    (rb & 0xff) << 16;
				}
			}
			at.a_rb += step.a_rb;
			at.a_ag += step.a_ag;
			at.b_rb += step.b_rb;
			at.b_ag += step.b_ag;
		}
		x += across;
	}
}

bool
pvrtc_unpack(const void *data, unsigned bits, unsigned width, unsigned height,
    bool small, void *pixels)
{
	struct picture p = { data, 0, 0, bits == 2 };
	unsigned across = bits == 2 ? 8 : 4, full, y;
	struct colours *colours, *top, *bottom, *other;
	uint8_t *weights, *row, *memory;

	/* A picture has at least 2 x 2 words; of those the first pixels. */
	p.columns = width > 2 * across ? width / across : 2;
	p.rows = height > 8 ? height / 4 : 2;
	full = p.columns * across;
	memory = malloc(2 * p.columns * sizeof(*colours) + 13 * full);
	if (memory == NULL)
		return false;
	colours = (struct colours *)(void *)memory;
	top = colours;
	bottom = colours + p.columns;
	row = memory + 2 * p.columns * sizeof(*colours);
	/* Three rows of words, by their number's rest, for weights_2. */
	weights = row + full;

	read_colours(&p, p.rows - 1, bottom);
	if (bits == 2) {
		weights_2(&p, p.rows - 1, weights + 2 * 4 * full);
		weights_2(&p, 0, weights);
	}
	for (y = 0; y < height; y++) {
		unsigned words = y / 4;

		if (y == 0 || y % 4 == 2) {
			/* The next row of centres. */
			other = top;
			top = bottom;
			bottom = other;
			read_colours(&p, (y + 2) / 4 & (p.rows - 1), bottom);
		}
		if (bits == 2) {
			unsigned here = words % 3, k = y % 4;
			uint8_t *at = weights + (here * 4 + k) * full;

			if (k == 0)
				weights_2(&p, (words + 1) & (p.rows - 1),
				    weights + (words + 1) % 3 * 4 * full);
			fill_gaps(k > 0 ? at - full :
			    weights + ((words + 2) % 3 * 4 + 3) * full, at,
			    k < 3 ? at + full :
			    weights + (words + 1) % 3 * 4 * full, full, row);
		} else {
			weights_4(&p, y, row);
		}
		unpack_row(&p, top, bottom, (y + 2) % 4, row, small,
		    (uint8_t *)pixels + (size_t)y * width * (small ? 2 : 4),
		    width);
	}
	free(memory);
	return true;
}
