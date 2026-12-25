/* VideoCore mailbox property interface (channel 8). */
#include "piboot.h"

#define MBOX(r)		(BCM2835_MBOX_BASE + (r))
#define TAG_BOARD_REV	0x00010002u
#define TAG_ARM_MEMORY	0x00010005u
#define TAG_SET_POWER	0x00028001u
#define REQUEST		0u
#define RESPONSE_OK	0x80000000u

static volatile uint32_t mbox_buf[32] __attribute__((aligned(16)));

static int mbox_call(void)
{
	/* ARM caches are off in PiBoot. Use the GPU's L2-coherent bus alias. */
	uint32_t msg = ((uint32_t)(uintptr_t)mbox_buf | 0x40000000u) | MBOX_CH_PROP;

	while (mmio_read(MBOX(MBOX_STATUS)) & MBOX_FULL)
		;
	mmio_write(MBOX(MBOX_WRITE), msg);
	for (;;) {
		while (mmio_read(MBOX(MBOX_STATUS)) & MBOX_EMPTY)
			;
		if (mmio_read(MBOX(MBOX_READ)) == msg)
			return mbox_buf[1] == RESPONSE_OK ? 0 : -1;
	}
}

/* Sends one tag; in[] (may be 0) is the request value, out[] receives the response. */
static int mbox_tag(uint32_t tag, uint32_t nwords, const uint32_t *in, uint32_t *out)
{
	uint32_t i = 0;
	mbox_buf[i++] = 0;			/* total size, filled below */
	mbox_buf[i++] = REQUEST;
	mbox_buf[i++] = tag;
	mbox_buf[i++] = nwords * 4;		/* value buffer size */
	mbox_buf[i++] = 0;			/* request code */
	for (uint32_t w = 0; w < nwords; w++)
		mbox_buf[i++] = in ? in[w] : 0;
	mbox_buf[i++] = 0;			/* end tag */
	mbox_buf[0] = i * 4;
	if (mbox_call() != 0)
		return -1;
	for (uint32_t w = 0; w < nwords; w++)
		out[w] = mbox_buf[5 + w];
	return 0;
}

int mbox_get_arm_memory(uint32_t *base, uint32_t *size)
{
	uint32_t v[2];
	if (mbox_tag(TAG_ARM_MEMORY, 2, 0, v) != 0)
		return -1;
	*base = v[0];
	*size = v[1];
	return 0;
}

int mbox_get_board_revision(uint32_t *rev)
{
	return mbox_tag(TAG_BOARD_REV, 1, 0, rev);
}

/* Powers a VideoCore power domain on, waiting until it is stable. */
int mbox_power_on(uint32_t device)
{
	uint32_t in[2] = { device, 3 };		/* bit 0: on, bit 1: wait */
	uint32_t out[2];
	if (mbox_tag(TAG_SET_POWER, 2, in, out) != 0)
		return -1;
	/* bit 0: now on; bit 1: no such device */
	return (out[1] & 3) == 1 ? 0 : -1;
}

/* Powers a VideoCore power domain off, waiting until it is stable. */
int mbox_power_off(uint32_t device)
{
	uint32_t in[2] = { device, 2 };		/* bit 0 clear: off, bit 1: wait */
	uint32_t out[2];
	if (mbox_tag(TAG_SET_POWER, 2, in, out) != 0)
		return -1;
	return (out[1] & 3) == 0 ? 0 : -1;
}
