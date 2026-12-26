/*
 * PiZXNU: the BCM2835's 3D unit, V3D (VideoCore IV).
 *
 * V3D works on a picture in two passes. The first runs a list of drawing
 * commands and notes, for each tile of 64 by 64 pixels, which triangles
 * touch it. The second goes over the tiles, draws each in memory of its own
 * and stores it. The unit has no MMU: it reads and writes physical memory,
 * so what it draws into must be contiguous, and nothing a program hands it
 * may be passed on unchecked.
 *
 * For now this turns the unit on and, with the boot argument v3dtest=1,
 * draws a triangle and checks it.
 *
 * Registers and commands: "VideoCore IV 3D Architecture Reference Guide",
 * Broadcom, 2013.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOBufferMemoryDescriptor.h>

extern "C" {
#include <pexpert/pexpert.h>
extern void	arm_dcache_clean_range(uint32_t va, uint32_t len);
extern void	arm_dcache_inval_range(uint32_t va, uint32_t len);
extern uint32_t	pe_arm_now_us(void);
extern int	pe_arm_mbox_call(uint32_t *msg, uint32_t len);
}

#define REG(offset)	(*(volatile uint32_t *)(0xF0C00000u + (offset)))
#define V3D_IDENT0	REG(0x000)
#define V3D_IDENT1	REG(0x004)
#define V3D_L2CACTL	REG(0x020)
#define V3D_SLCACTL	REG(0x024)
#define V3D_INTCTL	REG(0x030)
#define V3D_INTDIS	REG(0x038)
#define V3D_CTCS(n)	REG(0x100 + 4 * (n))	/* 0: binning, 1: rendering */
#define V3D_CTEA(n)	REG(0x108 + 4 * (n))
#define V3D_CTCA(n)	REG(0x110 + 4 * (n))
#define V3D_PCS		REG(0x130)
#define V3D_BFC		REG(0x134)
#define V3D_RFC		REG(0x138)
#define V3D_BPOS	REG(0x30C)
#define V3D_VPMBASE	REG(0x504)
#define V3D_ERRSTAT	REG(0xF20)

#define IDENT_V3D	0x02443356u		/* "V3D", version 2 */
#define L2_CLEAR	(1u << 2)
#define SLICES_CLEAR	0x0F0F0F0Fu
#define INT_ALL		0xFu
#define CT_RESET	(1u << 15)
#define CT_ERROR	(1u << 3)

#define TAG_ENABLE_QPU	0x00030012u
#define TAG_CLOCK_RATE	0x00030002u
#define TAG_ANSWERED	0x80000000u
#define CLOCK_V3D	5u

#define BUS_RAM		0x40000000u
#define TILE		64u
#define TIMEOUT_US	500000u

/* Commands. */
enum {
	CMD_FLUSH		= 4,
	CMD_START_BINNING	= 6,
	CMD_SIGNAL		= 7,
	CMD_WAIT		= 8,
	CMD_CALL		= 17,
	CMD_STORE		= 24,
	CMD_STORE_LAST		= 25,
	CMD_STORE_GENERAL	= 28,
	CMD_DRAW_ARRAY		= 33,
	CMD_LIST_FORMAT		= 56,
	CMD_NV_SHADER		= 65,
	CMD_CONFIGURATION	= 96,
	CMD_CLIP_WINDOW		= 102,
	CMD_VIEWPORT		= 103,
	CMD_BINNING_MODE	= 112,
	CMD_RENDERING_MODE	= 113,
	CMD_CLEAR_COLOURS	= 114,
	CMD_TILE		= 115,
};

/* A list of commands, whose operands are packed without alignment. */
class CommandList {
public:
	CommandList(uint8_t *start) : fNext(start) {}
	void	u8(uint32_t v)	{ *fNext++ = (uint8_t)v; }
	void	u16(uint32_t v)	{ u8(v); u8(v >> 8); }
	void	u32(uint32_t v)	{ u16(v); u16(v >> 16); }
	uint8_t	*end(void)	{ return fNext; }
private:
	uint8_t	*fNext;
};

class BCM2835V3D : public IOService {
	OSDeclareDefaultStructors(BCM2835V3D)
public:
	virtual bool	start(IOService *provider);
private:
	bool	powerOn(void);
	void	reset(void);
	bool	run(uint32_t list, uint32_t start, uint32_t end);
	bool	test(void);
	uint32_t	fClock;
};

#define super IOService
OSDefineMetaClassAndStructors(BCM2835V3D, IOService)

/* Also needed between two hardware blocks' registers. */
static void
barrier(void)
{
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
}

/* The firmware holds the unit's power and clock. */
bool
BCM2835V3D::powerOn(void)
{
	uint32_t on[] = { 0, 0, TAG_ENABLE_QPU, 4, 4, 1, 0 };
	uint32_t rate[] = { 0, 0, TAG_CLOCK_RATE, 8, 4, CLOCK_V3D, 0, 0 };

	if (pe_arm_mbox_call(on, sizeof(on)) != 0 ||
	    !(on[4] & TAG_ANSWERED) || on[5] != 0)
		return false;
	barrier();
	if (V3D_IDENT0 != IDENT_V3D)
		return false;
	if (pe_arm_mbox_call(rate, sizeof(rate)) == 0 &&
	    (rate[4] & TAG_ANSWERED))
		fClock = rate[6];
	return true;
}

void
BCM2835V3D::reset(void)
{
	barrier();
	V3D_CTCS(0) = CT_RESET;
	V3D_CTCS(1) = CT_RESET;
	V3D_INTDIS = INT_ALL;
	V3D_INTCTL = INT_ALL;
	V3D_BPOS = 0;
	V3D_VPMBASE = 0;	/* no memory kept for programs of our own */
	V3D_BFC = 1;
	V3D_RFC = 1;
	barrier();
}

/* Run a list, and wait until its pass is over. */
bool
BCM2835V3D::run(uint32_t list, uint32_t start, uint32_t end)
{
	volatile uint32_t &count = list == 0 ? V3D_BFC : V3D_RFC;
	uint32_t began;

	barrier();
	count = 1;		/* clears it */
	V3D_L2CACTL = L2_CLEAR;
	V3D_SLCACTL = SLICES_CLEAR;
	V3D_CTCA(list) = start;
	V3D_CTEA(list) = end;	/* starts it */
	began = pe_arm_now_us();
	while ((count & 0xFF) == 0) {
		if ((V3D_CTCS(list) & CT_ERROR) ||
		    pe_arm_now_us() - began > TIMEOUT_US) {
			IOLog("BCM2835V3D: list %u stopped at 0x%x of 0x%x to "
			    "0x%x: status 0x%x, pipeline 0x%x, errors 0x%x\n",
			    list, V3D_CTCA(list), start, end, V3D_CTCS(list),
			    V3D_PCS, V3D_ERRSTAT);
			reset();
			return false;
		}
	}
	barrier();
	return true;
}

/*
 * The test picture: a triangle with a red, a green and a blue corner on dark
 * grey. Its corners are given in pixels, so only a pixel shader is needed.
 */
#define TEST_WIDTH	320u
#define TEST_HEIGHT	480u
#define TEST_GREY	0xFF202020u
#define TILES_X		((TEST_WIDTH + TILE - 1) / TILE)
#define TILES_Y		((TEST_HEIGHT + TILE - 1) / TILE)

struct TestVertex {
	int16_t	x, y;			/* 1/16 pixel */
	float	z, one_over_w;
	float	red, green, blue;
};

struct TestMemory {
	uint32_t	picture[TEST_WIDTH * TEST_HEIGHT];
	uint8_t		tile_lists[64 * 1024] __attribute__((aligned(4096)));
	uint8_t		tile_states[48 * TILES_X * TILES_Y]
			    __attribute__((aligned(4096)));
	uint8_t		binning[256] __attribute__((aligned(16)));
	uint8_t		rendering[1024] __attribute__((aligned(16)));
	uint32_t	shader[20] __attribute__((aligned(16)));
	uint32_t	record[4] __attribute__((aligned(16)));
	TestVertex	vertices[3] __attribute__((aligned(16)));
};

/* Each colour is (varying * W) + C, then packed into a byte of r3. */
static const uint32_t test_shader[20] = {
	0x203e3037, 0x100049e0,	/* fmul r0, ra15, vary */
	0x213e3177, 0x10024821,	/* fadd r0, r0, r5; fmul r1, ra15, vary */
	0x213e3377, 0x10024862,	/* fadd r1, r1, r5; fmul r2, ra15, vary */
	0xff000000, 0xe00248e7,	/* load r3, 0xff000000 */
	0x819e7540, 0x116248a3,	/* fadd r2, r2, r5; mov r3.8c, r0 */
	0x809e7009, 0x115049e3,	/* mov r3.8b, r1 */
	0x809e7012, 0x114049e3,	/* mov r3.8a, r2 */
	0x159e76c0, 0x30020ba7,	/* mov tlb_color_all, r3; end */
	0x009e7000, 0x100009e7,	/* nop */
	0x009e7000, 0x500009e7,	/* nop; unlock the scoreboard */
};

static const TestVertex test_vertices[3] = {
	{ 160 * 16,  80 * 16, 0.5f, 1.0f, 1.0f, 0.0f, 0.0f },
	{  40 * 16, 400 * 16, 0.5f, 1.0f, 0.0f, 1.0f, 0.0f },
	{ 280 * 16, 400 * 16, 0.5f, 1.0f, 0.0f, 0.0f, 1.0f },
};

static bool
near(uint32_t pixel, uint32_t want)
{
	for (uint32_t shift = 0; shift < 32; shift += 8) {
		int32_t off = (int32_t)(pixel >> shift & 0xFF) -
		    (int32_t)(want >> shift & 0xFF);

		if (off < -12 || off > 12)
			return false;
	}
	return true;
}

bool
BCM2835V3D::test(void)
{
	static const struct { uint32_t x, y, colour; } points[] = {
		{   4,   4, TEST_GREY }, { 316, 476, TEST_GREY },
		{  60, 100, TEST_GREY }, { 260, 100, TEST_GREY },
		{ 160,  92, 0xFFF60505 }, {  50, 395, 0xFF04F20A },
		{ 270, 395, 0xFF040AF2 }, { 160, 293, 0xFF555555 },
	};
	IOBufferMemoryDescriptor *md;
	TestMemory *m;
	uint32_t bus, x, y, i, began, binned, drawn;
	bool ok = true;

	md = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
	    kIODirectionInOut | kIOMemoryPhysicallyContiguous,
	    sizeof(TestMemory), PAGE_SIZE);
	if (md == NULL) {
		IOLog("BCM2835V3D: no memory for the test\n");
		return false;
	}
	m = (TestMemory *)md->getBytesNoCopy();
	bus = BUS_RAM | (uint32_t)md->getPhysicalAddress();
	bzero(m, sizeof(*m));
#define BUS(field)	(bus + (uint32_t)offsetof(TestMemory, field))
	bcopy(test_shader, m->shader, sizeof(test_shader));
	bcopy(test_vertices, m->vertices, sizeof(test_vertices));
	/* One thread; bytes to a vertex; varyings. */
	m->record[0] = 1u | sizeof(TestVertex) << 8 | 3u << 24;
	m->record[1] = BUS(shader);
	m->record[2] = 0;
	m->record[3] = BUS(vertices);

	CommandList b(m->binning);
	b.u8(CMD_BINNING_MODE);
	b.u32(BUS(tile_lists));
	b.u32(sizeof(m->tile_lists));
	b.u32(BUS(tile_states));
	b.u8(TILES_X);
	b.u8(TILES_Y);
	b.u8(1u << 2 | 2u << 5);	/* clear the states; blocks of 128 */
	b.u8(CMD_START_BINNING);
	b.u8(CMD_LIST_FORMAT);
	b.u8(0x12);			/* triangles, 16-bit indices */
	b.u8(CMD_CLIP_WINDOW);
	b.u16(0);
	b.u16(0);
	b.u16(TEST_WIDTH);
	b.u16(TEST_HEIGHT);
	b.u8(CMD_CONFIGURATION);
	b.u8(3);			/* both faces */
	b.u8(7u << 4);			/* depth test: always */
	b.u8(0);
	b.u8(CMD_VIEWPORT);
	b.u16(0);
	b.u16(0);
	b.u8(CMD_NV_SHADER);
	b.u32(BUS(record));
	b.u8(CMD_DRAW_ARRAY);
	b.u8(4);			/* triangles */
	b.u32(3);
	b.u32(0);
	b.u8(CMD_SIGNAL);
	b.u8(CMD_FLUSH);

	CommandList r(m->rendering);
	r.u8(CMD_CLEAR_COLOURS);
	r.u32(TEST_GREY);
	r.u32(TEST_GREY);
	r.u32(0xFFFFFF);
	r.u8(0);
	/* Storing a tile clears the next one: store nothing, once. */
	r.u8(CMD_TILE);
	r.u8(0);
	r.u8(0);
	r.u8(CMD_STORE_GENERAL);
	r.u16(0);
	r.u32(0);
	r.u8(CMD_RENDERING_MODE);
	r.u32(BUS(picture));
	r.u16(TEST_WIDTH);
	r.u16(TEST_HEIGHT);
	r.u16(1u << 2);			/* 32 bits a pixel, in rows */
	for (y = 0; y < TILES_Y; y++) {
		for (x = 0; x < TILES_X; x++) {
			r.u8(CMD_TILE);
			r.u8(x);
			r.u8(y);
			if (x == 0 && y == 0)
				r.u8(CMD_WAIT);
			r.u8(CMD_CALL);
			r.u32(BUS(tile_lists) + (y * TILES_X + x) * 32);
			r.u8(x == TILES_X - 1 && y == TILES_Y - 1 ?
			    CMD_STORE_LAST : CMD_STORE);
		}
	}
	arm_dcache_clean_range((uint32_t)m, sizeof(*m));

	began = pe_arm_now_us();
	ok = run(0, BUS(binning), BUS(binning) +
	    (uint32_t)(b.end() - m->binning));
	binned = pe_arm_now_us();
	ok = ok && run(1, BUS(rendering), BUS(rendering) +
	    (uint32_t)(r.end() - m->rendering));
	drawn = pe_arm_now_us();
	arm_dcache_inval_range((uint32_t)m, sizeof(*m));

	for (i = 0; ok && i < sizeof(points) / sizeof(points[0]); i++) {
		uint32_t p = m->picture[points[i].y * TEST_WIDTH + points[i].x];

		if (!near(p, points[i].colour)) {
			IOLog("BCM2835V3D: pixel %u,%u is 0x%08x, not "
			    "0x%08x\n", points[i].x, points[i].y, p,
			    points[i].colour);
			ok = false;
		}
	}
	/* The picture, every eighth pixel, for the one who looks at the log. */
	for (y = 4; y < TEST_HEIGHT; y += 8) {
		char row[TEST_WIDTH / 8 * 3 + 1];

		for (x = 4, i = 0; x < TEST_WIDTH; x += 8, i += 3) {
			uint32_t p = m->picture[y * TEST_WIDTH + x];

			snprintf(row + i, 4, "%x%x%x", p >> 20 & 15,
			    p >> 12 & 15, p >> 4 & 15);
		}
		IOLog("v3d: %s\n", row);
	}
	IOLog("BCM2835V3D: test %s: sorted in %u us, drawn in %u us\n",
	    ok ? "passed" : "FAILED", binned - began, drawn - binned);
	md->release();
	return ok;
#undef BUS
}

bool
BCM2835V3D::start(IOService *provider)
{
	static bool absent;		/* starting is tried again and again */
	uint32_t wanted = 0, ident;

	if (absent || !super::start(provider))
		return false;
	if (!powerOn()) {
		absent = true;
		IOLog("BCM2835V3D: no 3D unit\n");
		return false;
	}
	reset();
	ident = V3D_IDENT1;
	IOLog("BCM2835V3D: revision %u, %u slices of %u processors, %u MHz\n",
	    ident & 15, ident >> 4 & 15, ident >> 8 & 15, fClock / 1000000);
	if (PE_parse_boot_argn("v3dtest", &wanted, sizeof(wanted)) && wanted)
		(void)test();
	registerService();
	return true;
}
