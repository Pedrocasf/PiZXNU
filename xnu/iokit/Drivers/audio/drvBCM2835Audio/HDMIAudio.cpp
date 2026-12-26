/*
 * PiZXNU: the BCM2835's sound output, over HDMI.
 *
 * The HDMI block takes samples as S/PDIF (IEC 60958) words from a FIFO that
 * a DMA channel fills. The DMA goes around a ring of pages for ever, and its
 * source address tells what is being played; there are no interrupts.
 *
 * It never stops: a screen may stay silent for its first second or so of
 * sound, and would swallow a click. Between sounds the ring holds silence.
 *
 * The firmware sets up the picture. Whether the screen takes sound is its
 * decision too: only then does it turn on the packets that carry it.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOLib.h>
#include "HDMIAudio.h"

extern "C" {
#include <kern/clock.h>
#include <vm/pmap.h>
#include <pexpert/arm/bcm2835.h>
extern ppnum_t	pmap_find_phys(pmap_t pmap, addr64_t va);
extern void	arm_dcache_clean_range(uint32_t va, uint32_t len);
extern uint32_t	pe_arm_now_us(void);
extern int	pe_arm_mbox_call(uint32_t *msg, uint32_t len);
}

#define MIN(a, b)	((a) < (b) ? (a) : (b))
#define REG(offset)	(*(volatile uint32_t *)(0xF0000000u + (offset)))

/* A DMA channel: one of those the firmware leaves to us. */
#define DMA_CHANNEL	5u
#define DMA(r)		REG(0x007000u + DMA_CHANNEL * 0x100u + (r))
#define DMA_ENABLE	REG(0x007FF0u)
#define DMA_CS		0x00u
#define DMA_BLOCK	0x04u
#define DMA_SOURCE	0x0Cu
#define CS_ACTIVE	(1u << 0)
#define CS_END_INT	(3u << 1)
#define CS_PRIORITY	((8u << 16) | (15u << 20))
#define CS_WAIT_WRITES	(1u << 28)
#define CS_RESET	(1u << 31)
#define TI_WAIT_RESP	(1u << 3)
#define TI_DEST_DREQ	(1u << 6)
#define TI_SOURCE_INC	(1u << 8)
#define TI_HDMI		(17u << 16)
#define BUS_RAM		0x40000000u
#define BUS_MAI_DATA	0x7E808020u

/* The HDMI block's registers. MAI is its sound bus. */
#define MAI_CTL		REG(0x808014u)
#define MAI_THR		REG(0x808018u)
#define MAI_FMT		REG(0x80801Cu)
#define MAI_SMP		REG(0x80802Cu)
#define MAI_CTL_RESET	(1u << 0)
#define MAI_CTL_ERRORS	((3u << 1) | (1u << 15))
#define MAI_CTL_ENABLE	(1u << 3)
#define MAI_CTL_STEREO	(2u << 4)
#define MAI_CTL_FLUSH	(1u << 9)
#define MAI_CTL_WHOLE	((1u << 12) | (1u << 13))
#define HDMI_MAI_MAP	REG(0x902090u)
#define HDMI_MAI_CONFIG	REG(0x902094u)
#define HDMI_AUDIO_CFG	REG(0x90209Cu)
#define HDMI_PACKETS	REG(0x9020A0u)
#define HDMI_PACKETS_ON	REG(0x9020A4u)
#define HDMI_N		REG(0x9020A8u)
#define HDMI_CTS0	REG(0x9020ACu)
#define HDMI_CTS1	REG(0x9020B0u)
#define HDMI_SCHEDULER	REG(0x9020C0u)
#define HDMI_PHY_CTL0	REG(0x9022C4u)
#define HDMI_AUDIO_PACKET(i)	REG(0x902490u + 4u * (i))
#define PACKETS_ENABLE	(1u << 16)
#define PACKET_AUDIO	(1u << 4)
#define PHY_RNG_OFF	(1u << 25)

/* Clocks, to work out the sound's own. */
#define CM_HSMDIV	REG(0x10108Cu)
#define PLLH_CTRL	REG(0x102960u)
#define PLLH_FRAC	REG(0x102A60u)
#define PLLH_ANA1	REG(0x102074u)
#define PLLD_HZ		500000000u
#define CRYSTAL_HZ	19200000u

/* The ring: a whole number of S/PDIF blocks, two words to a frame. */
#define RING_PAGES	12u
#define PAGE_FRAMES	(PAGE_SIZE / 8u)
#define RING_FRAMES	(RING_PAGES * PAGE_FRAMES)
#define BLOCK_FRAMES	192u

struct DMABlock {
	uint32_t	info, source, dest, bytes, stride, next, unused[2];
};

static uint32_t	*ring;
static DMABlock	*blocks;
static uint32_t	page_bus[RING_PAGES], blocks_bus;
static bool	present, running;
static uint64_t	started;		/* absolute time */
static uint64_t	position;
static uint32_t	first_slot;		/* where in the ring position 0 is */
static uint32_t	last_us;

/*
 * Also needed between reads of two different hardware blocks: without it the
 * BCM2835 may answer them in the wrong order, each with the other's value.
 */
static void
barrier(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
}

static uint32_t
bus_address(void *va)
{
	ppnum_t page = pmap_find_phys(kernel_pmap, (addr64_t)(uintptr_t)va);

	return BUS_RAM | ((uint32_t)page << PAGE_SHIFT) |
	    ((uint32_t)(uintptr_t)va & PAGE_MASK);
}

/* The fraction n / m closest to hsm / rate, with m up to 256. */
static uint32_t
sample_divider(uint32_t hsm)
{
	uint32_t m, best_m = 1, best_n = 0;
	uint64_t best = ~0ULL;

	for (m = 1; m <= 256; m++) {
		uint64_t want = (uint64_t)hsm * m;
		uint32_t n = (uint32_t)((want + SOUND_RATE / 2) / SOUND_RATE);
		int64_t off = (int64_t)(want - (uint64_t)n * SOUND_RATE);
		uint64_t error = (uint64_t)(off < 0 ? -off : off) * 256 / m;

		if (n < (1u << 24) && error < best) {
			best = error;
			best_m = m;
			best_n = n;
		}
	}
	return best_n << 8 | (best_m - 1);
}

static bool
audio_packet(bool on)
{
	uint32_t tries;

	if (on)
		HDMI_PACKETS |= PACKET_AUDIO;
	else
		HDMI_PACKETS &= ~PACKET_AUDIO;
	for (tries = 0; tries < 100; tries++) {
		if (((HDMI_PACKETS_ON & PACKET_AUDIO) != 0) == on)
			return true;
		IOSleep(1);
	}
	return false;
}

/*
 * One S/PDIF word: the sample in bits 12 to 27, a bit of the status block,
 * and even parity. The first frame of a block is marked.
 */
static uint32_t
spdif_word(int16_t sample, uint32_t frame)
{
	/* A consumer's PCM, to be copied freely; 44.1 kHz; 16 bits. */
	static const uint8_t status[5] = { 0x04, 0, 0, 0, 0x02 };
	uint32_t w = (uint32_t)(uint16_t)sample << 12, p;

	if (frame < 40 && (status[frame / 8] >> (frame % 8) & 1))
		w |= 1u << 30;
	p = w ^ w >> 16;
	p ^= p >> 8;
	p ^= p >> 4;
	w |= (0x6996u >> (p & 15) & 1) << 31;
	return frame == 0 ? w | 0xF : w;
}

/* Fill the ring with silence. */
static void
silence(void)
{
	uint32_t f;

	for (f = 0; f < 2 * RING_FRAMES; f++)
		ring[f] = spdif_word(0, f / 2 % BLOCK_FRAMES);
	arm_dcache_clean_range((uint32_t)ring, RING_PAGES * PAGE_SIZE);
	barrier();
}

/* Send the ring to the screen, over and over. */
static void
stream(void)
{
	barrier();
	DMA_ENABLE |= 1u << DMA_CHANNEL;
	DMA(DMA_CS) = CS_RESET;
	while (DMA(DMA_CS) & CS_RESET)
		;
	DMA(DMA_CS) = CS_END_INT;
	DMA(DMA_BLOCK) = blocks_bus;
	barrier();
	MAI_CTL = MAI_CTL_FLUSH | MAI_CTL_ERRORS;
	barrier();
	DMA(DMA_CS) = CS_WAIT_WRITES | CS_PRIORITY | CS_ACTIVE;
	barrier();
	HDMI_PHY_CTL0 &= ~PHY_RNG_OFF;
	MAI_CTL = MAI_CTL_STEREO | MAI_CTL_WHOLE | MAI_CTL_ENABLE;
	barrier();
}

/* The frame of the ring being played, unless the DMA is between two pages. */
static bool
playing_slot(uint32_t *slot)
{
	uint32_t block, source, i;

	/*
	 * The page comes from the block being worked on: at a page's end the
	 * source address may be that of another page's start.
	 */
	barrier();
	do {
		block = DMA(DMA_BLOCK);
		source = DMA(DMA_SOURCE);
	} while (block != DMA(DMA_BLOCK));
	barrier();
	i = (block - blocks_bus) / sizeof(DMABlock);
	if (i >= RING_PAGES || source - page_bus[i] > PAGE_SIZE)
		return false;
	*slot = (i * PAGE_FRAMES + (source - page_bus[i]) / 8) % RING_FRAMES;
	return true;
}

bool
hdmi_audio_init(void)
{
	uint32_t hsm, pixel, mult, div, frac, i, n = 6272;
	uint32_t msg[8] = { sizeof(msg), 0, 0x00060001, 4, 0, 0, 0, 0 };

	/* QEMU has none of these registers, and they read as 0. */
	div = (CM_HSMDIV >> 4) & 0xFFF;
	if (div == 0 || (PLLH_CTRL & 0x3FF) == 0) {
		IOLog("HDMI sound: no such hardware, silent\n");
		return false;
	}
	barrier();
	hsm = (uint32_t)(((uint64_t)PLLD_HZ << 8) / div);
	mult = PLLH_CTRL & 0x3FF;
	frac = PLLH_FRAC & 0xFFFFF;
	i = (PLLH_CTRL >> 12) & 7;
	pixel = i == 0 ? 0 : (uint32_t)((((uint64_t)CRYSTAL_HZ *
	    ((mult << 20) + frac)) >> 20) / i / 10);
	if (PLLH_ANA1 & (1u << 11))
		pixel *= 2;
	IOLog("HDMI sound: scheduler 0x%x packets 0x%x, HSM %u Hz, "
	    "pixels %u Hz\n", HDMI_SCHEDULER, HDMI_PACKETS, hsm, pixel);
	if (!(HDMI_PACKETS & PACKETS_ENABLE) || pixel == 0) {
		IOLog("HDMI sound: this screen takes none, silent\n");
		return false;
	}
	if (pe_arm_mbox_call(msg, sizeof(msg)) != 0 ||
	    !(msg[5] & (1u << DMA_CHANNEL))) {
		IOLog("HDMI sound: DMA channel %u is taken (0x%x)\n",
		    DMA_CHANNEL, msg[5]);
		return false;
	}

	ring = (uint32_t *)IOMallocAligned(RING_PAGES * PAGE_SIZE, PAGE_SIZE);
	blocks = (DMABlock *)IOMallocAligned(PAGE_SIZE, PAGE_SIZE);
	if (ring == NULL || blocks == NULL)
		return false;
	blocks_bus = bus_address(blocks);
	for (i = 0; i < RING_PAGES; i++) {
		page_bus[i] = bus_address((uint8_t *)ring + i * PAGE_SIZE);
		blocks[i].info = TI_WAIT_RESP | TI_DEST_DREQ | TI_SOURCE_INC |
		    TI_HDMI;
		blocks[i].source = page_bus[i];
		blocks[i].dest = BUS_MAI_DATA;
		blocks[i].bytes = PAGE_SIZE;
		blocks[i].stride = 0;
		blocks[i].next = blocks_bus +
		    (i + 1) % RING_PAGES * sizeof(DMABlock);
	}
	arm_dcache_clean_range((uint32_t)blocks, PAGE_SIZE);
	barrier();

	MAI_CTL = MAI_CTL_RESET | MAI_CTL_FLUSH | MAI_CTL_ERRORS;
	MAI_SMP = sample_divider(hsm);
	MAI_FMT = 8u << 8 | 2u << 16;		/* 44100 Hz, PCM */
	MAI_THR = 0x10101010u;
	HDMI_MAI_CONFIG = 3u << 26 | 3u;	/* bit order; two channels */
	HDMI_MAI_MAP = 1u << 3;			/* channel 1 to 1 */
	HDMI_AUDIO_CFG = 1u << 29 | 1u << 24 | 0xFu << 10 | 3u;
	/* What the screen makes its sound clock from: rate = p N / 128 CTS. */
	HDMI_N = 1u << 24 | n;
	HDMI_CTS0 = HDMI_CTS1 = (uint32_t)(((uint64_t)pixel * n +
	    64ULL * SOUND_RATE) / (128ULL * SOUND_RATE));
	/* The packet that says: two channels, the rest as in the stream. */
	audio_packet(false);
	HDMI_AUDIO_PACKET(0) = 0x000A0184u;
	HDMI_AUDIO_PACKET(1) = 0x00000170u;
	for (i = 2; i <= 8; i++)
		HDMI_AUDIO_PACKET(i) = 0;
	barrier();
	if (!audio_packet(true))
		IOLog("HDMI sound: no sound packets are sent\n");
	silence();
	stream();
	present = true;
	return true;
}

void
hdmi_audio_write(uint64_t at, const int16_t *samples, uint32_t frames)
{
	if (!present)
		return;
	while (frames > 0) {
		uint32_t slot = (uint32_t)((first_slot + at) % RING_FRAMES);
		uint32_t n = MIN(frames, RING_FRAMES - slot), i;
		uint32_t *to = ring + 2 * slot, f = slot % BLOCK_FRAMES;

		for (i = 0; i < n; i++) {
			to[2 * i] = spdif_word(samples[2 * i], f);
			to[2 * i + 1] = spdif_word(samples[2 * i + 1], f);
			if (++f == BLOCK_FRAMES)
				f = 0;
		}
		arm_dcache_clean_range((uint32_t)to, 8 * n);
		at += n;
		samples += 2 * n;
		frames -= n;
	}
	barrier();
}

uint32_t
hdmi_audio_room(void)
{
	return RING_FRAMES - PAGE_FRAMES;
}

bool
hdmi_audio_start(void)
{
	uint32_t slot, tries;

	if (running)
		return true;
	position = 0;
	if (present) {
		for (tries = 0; !playing_slot(&slot); tries++)
			if (tries == 1000)
				return false;
		first_slot = slot;
	}
	started = mach_absolute_time();
	last_us = pe_arm_now_us();
	running = true;
	return true;
}

void
hdmi_audio_stop(void)
{
	if (!running)
		return;
	running = false;
	if (present)
		silence();
}

uint64_t
hdmi_audio_position(void)
{
	uint32_t slot, now, moved, guess;

	if (!running)
		return position;
	if (!present) {
		uint64_t ns, passed = mach_absolute_time() - started;

		absolutetime_to_nanoseconds(*(AbsoluteTime *)&passed, &ns);
		position = ns / 1000 * SOUND_RATE / 1000000;
		return position;
	}
	if (!playing_slot(&slot))
		return position;
	now = pe_arm_now_us();
	barrier();
	moved = (slot + RING_FRAMES -
	    (uint32_t)((first_slot + position) % RING_FRAMES)) % RING_FRAMES;
	/* Whole rounds since the last look, by the clock. */
	guess = (uint32_t)((uint64_t)(now - last_us) * SOUND_RATE / 1000000);
	if (moved > RING_FRAMES - 16 && guess < RING_FRAMES / 2)
		return position;		/* a step back: not yet */
	if (guess > moved)
		moved += (guess - moved + RING_FRAMES / 2) / RING_FRAMES *
		    RING_FRAMES;
	position += moved;
	last_us = now;
	return position;
}
