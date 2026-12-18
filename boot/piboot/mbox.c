/* VideoCore mailbox property interface (channel 8). */
#include "piboot.h"

#define MBOX(r)		(BCM2835_MBOX_BASE + (r))
#define TAG_BOARD_REV	0x00010002u
#define TAG_ARM_MEMORY	0x00010005u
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

static int mbox_get_tag(uint32_t tag, uint32_t nwords, uint32_t *out)
{
	uint32_t i = 0;
	mbox_buf[i++] = 0;			/* total size, filled below */
	mbox_buf[i++] = REQUEST;
	mbox_buf[i++] = tag;
	mbox_buf[i++] = nwords * 4;		/* value buffer size */
	mbox_buf[i++] = 0;			/* request code */
	for (uint32_t w = 0; w < nwords; w++)
		mbox_buf[i++] = 0;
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
	if (mbox_get_tag(TAG_ARM_MEMORY, 2, v) != 0)
		return -1;
	*base = v[0];
	*size = v[1];
	return 0;
}

int mbox_get_board_revision(uint32_t *rev)
{
	return mbox_get_tag(TAG_BOARD_REV, 1, rev);
}
