/*
 * PiZXNU: the BCM2835 property mailbox, the one channel through which
 * drivers ask the GPU's firmware for things (power, clocks, a framebuffer).
 *
 * There is a single mailbox and drivers start at the same time, so all of
 * them go through here.
 */
#include <mach/mach_types.h>
#include <kern/simple_lock.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm/bcm2835.h>
#include <vm/pmap.h>
#include <string.h>

extern ppnum_t pmap_find_phys(pmap_t pmap, addr64_t va);
extern void arm_dcache_clean_range(uint32_t va, uint32_t len);
extern void arm_dcache_inval_range(uint32_t va, uint32_t len);
extern uint32_t pe_arm_now_us(void);

void	pe_arm_mbox_init(void);
int	pe_arm_mbox_call(uint32_t *msg, uint32_t len);

#define MBOX_VIRT	(0xF0000000u + (BCM2835_MBOX_BASE - BCM2835_PERIPH_BASE))
#define MBOX1_STATUS	0x38
#define MBOX_GPU_BUS	0x40000000u
#define MBOX_OK		0x80000000u
#define MBOX_MAX_BYTES	256u
#define MBOX_TIMEOUT_US	500000u

/* Alone in its cache lines, and never across a page. */
static uint32_t mbox_buf[MBOX_MAX_BYTES / 4] __attribute__((aligned(256)));
decl_simple_lock_data(static, mbox_lock)

static inline volatile uint32_t *
mbox_reg(uint32_t off)
{
	return (volatile uint32_t *)(uintptr_t)(MBOX_VIRT + off);
}

static inline void
mbox_barrier(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
}

void
pe_arm_mbox_init(void)
{
	simple_lock_init(&mbox_lock, 0);
}

static int
mbox_exchange(uint32_t bus)
{
	uint32_t start = pe_arm_now_us();

	/* Drop answers nobody waited for. */
	while (!(*mbox_reg(MBOX_STATUS) & MBOX_EMPTY)) {
		(void)*mbox_reg(MBOX_READ);
		if (pe_arm_now_us() - start >= MBOX_TIMEOUT_US)
			return -1;
	}
	while (*mbox_reg(MBOX1_STATUS) & MBOX_FULL) {
		if (pe_arm_now_us() - start >= MBOX_TIMEOUT_US)
			return -1;
	}
	mbox_barrier();
	*mbox_reg(MBOX_WRITE) = bus | MBOX_CH_PROP;
	mbox_barrier();
	while (*mbox_reg(MBOX_STATUS) & MBOX_EMPTY) {
		if (pe_arm_now_us() - start >= MBOX_TIMEOUT_US)
			return -1;
	}
	return *mbox_reg(MBOX_READ) == (bus | MBOX_CH_PROP) ? 0 : -1;
}

/*
 * Sends a whole property message (size, code, tags, end tag) and copies the
 * answer back over it. Returns 0 if the firmware understood the message; each
 * tag's own answer bit is the caller's to check. Thread context only.
 */
int
pe_arm_mbox_call(uint32_t *msg, uint32_t len)
{
	uint32_t va = (uint32_t)(uintptr_t)mbox_buf;
	uint32_t bus;
	ppnum_t pn;
	int err = -1;

	if (len < 12 || len > MBOX_MAX_BYTES || (len & 3))
		return -1;
	pn = pmap_find_phys(kernel_pmap, (addr64_t)va);
	if (pn == 0)
		return -1;
	bus = MBOX_GPU_BUS | ((uint32_t)pn << 12) | (va & 0xFFFu);

	simple_lock(&mbox_lock);
	memcpy(mbox_buf, msg, len);
	mbox_buf[0] = len;
	mbox_buf[1] = 0;
	arm_dcache_clean_range(va, MBOX_MAX_BYTES);
	arm_dcache_inval_range(va, MBOX_MAX_BYTES);
	if (mbox_exchange(bus) == 0) {
		arm_dcache_inval_range(va, MBOX_MAX_BYTES);
		memcpy(msg, mbox_buf, len);
		err = (msg[1] == MBOX_OK) ? 0 : -1;
	}
	simple_unlock(&mbox_lock);
	return err;
}
