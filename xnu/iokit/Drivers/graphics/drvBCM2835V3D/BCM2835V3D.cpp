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
 * A program gets memory and hands in jobs (v3d_user.h). A job's commands are
 * checked while they are copied into memory the program can't reach
 * (vc4_validate*.c, vc4_render_cl.c). A thread runs the jobs in order. If one
 * hangs, the unit is reset, and the next has its turn.
 *
 * With the boot argument v3dtest=1 a triangle is drawn and checked at the
 * start; v3ddebug=1 says why jobs are refused.
 *
 * Registers and commands: "VideoCore IV 3D Architecture Reference Guide",
 * Broadcom, 2013.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include "../drvBCM2835Display/IOCoreSurface.h"
#include "v3d_user.h"
#include "vc4_drv.h"

extern "C" {
#include <pexpert/pexpert.h>
#include <pexpert/arm/bcm2835.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
extern kern_return_t	kernel_thread_start_priority(
		    thread_continue_t continuation, void *parameter,
		    integer_t priority, thread_t *thread);
extern void	arm_irq_enable1(uint32_t bits);
extern void	arm_irq_disable1(uint32_t bits);
extern vm_offset_t	arm_contiguous_memory(vm_size_t size,
		    uint32_t *physical);
extern void	pe_arm_set_v3d_handler(void (*handler)(void *), void *arg);
extern void	arm_dcache_clean_range(uint32_t va, uint32_t len);
extern void	arm_dcache_flush_range(uint32_t va, uint32_t len);
extern void	arm_dcache_inval_range(uint32_t va, uint32_t len);
extern uint32_t	pe_arm_now_us(void);
extern int	pe_arm_mbox_call(uint32_t *msg, uint32_t len);
}

#define REG(offset)	(*(volatile uint32_t *)(0xF0C00000u + (offset)))
#define V3D_IDENT0	REG(0x000)
#define V3D_IDENT1	REG(0x004)
#define V3D_IDENT2	REG(0x008)
#define V3D_L2CACTL	REG(0x020)
#define V3D_SLCACTL	REG(0x024)
#define V3D_INTCTL	REG(0x030)
#define V3D_INTENA	REG(0x034)
#define V3D_INTDIS	REG(0x038)
#define V3D_CTCS(n)	REG(0x100 + 4 * (n))	/* 0: binning, 1: rendering */
#define V3D_CTEA(n)	REG(0x108 + 4 * (n))
#define V3D_CTCA(n)	REG(0x110 + 4 * (n))
#define V3D_PCS		REG(0x130)
#define V3D_BFC		REG(0x134)
#define V3D_RFC		REG(0x138)
#define V3D_BPOA	REG(0x308)
#define V3D_BPOS	REG(0x30C)
#define V3D_VPMBASE	REG(0x504)
#define V3D_ERRSTAT	REG(0xF20)

/*
 * The unit's reset, and its bridges to the bus (0: slave, 1: master). Between
 * two units a barrier is needed: what they answer may come in the wrong order.
 */
#define PM_GRAFX	(*(volatile uint32_t *)0xF010010Cu)
#define PM_V3D_RUNS	(1u << 6)
/* The clock manager's part for the unit. */
#define CM_V3DCTL	(*(volatile uint32_t *)0xF0101038u)
#define CM_ENABLE	(1u << 4)
#define CM_BUSY		(1u << 7)
#define ASB_V3D(n)	(*(volatile uint32_t *)(0xF000A008u + 4 * (n)))
#define ASB_STOP	(1u << 0)
#define ASB_STOPPED	(1u << 1)

#define IDENT_V3D	0x02443356u		/* "V3D", version 2 */
#define L2_CLEAR	(1u << 2)
#define SLICES_CLEAR	0x0F0F0F0Fu
#define INT_ALL		0xFu
#define INT_DRAWN	(1u << 0)
#define INT_SORTED	(1u << 1)
#define INT_NO_MEMORY	(1u << 2)
#define PCS_NO_MEMORY	(1u << 8)
#define CT_RESET	(1u << 15)
#define CT_ERROR	(1u << 3)

#define TAG_ENABLE_QPU	0x00030012u
#define TAG_CLOCK_RATE	0x00030002u
#define TAG_ANSWERED	0x80000000u
#define CLOCK_V3D	5u

/*
 * The VideoCore's own interrupt controller: four bits for each interrupt,
 * eight interrupts to a register, 0 being off. V3D's is number 10.
 */
#define VPU_INT_MASK1	(*(volatile uint32_t *)0xF0002014u)
#define VPU_INT_V3D	(0xFu << 8)

#define BUS_RAM		0x40000000u
#define TILE		64u
#define TIMEOUT_US	500000u		/* for the test */
#define HANG_MS		500u		/* without getting any further */

/*
 * All memory for the 3D unit comes from one contiguous piece, taken at the
 * start: later there might be none left. The first part is the binner's.
 */
#define POOL_BYTES	(64u << 20)
#define POOL_LEAST	(8u << 20)
#define POOL_PAGES	(POOL_BYTES / PAGE_SIZE)
#define BIN_BYTES	(512u << 10)	/* what a job begins with */
#define SPILL_BYTES	(1536u << 10)	/* what it gets if that is not enough */
#define CLIENT_HANDLES	4096u
#define QUEUE_MAX	8u		/* jobs waiting; more must wait to join */
#define JOB_BYTES	(4u << 20)	/* a job's commands at most */
#define JOB_BUFFERS	4096u
#define JOB_SHADERS	65536u
#define SHADER_BYTES	(64u << 10)
#define WORKER_PRIORITY	60		/* above every program's thread */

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

class BCM2835V3D;

/* Pages of the pool, known to a program by a handle. */
class V3DBuffer : public IOGeneralMemoryDescriptor {
	OSDeclareDefaultStructors(V3DBuffer)
public:
	static V3DBuffer	*create(BCM2835V3D *unit, uint32_t size);
	void			setCached(void) { fCached = true; }
	void			leaveCache(void);
	virtual IOReturn	doMap(vm_map_t map, IOVirtualAddress *address,
				    IOOptionBits options, IOByteCount offset,
				    IOByteCount length);
	vc4_bo			fObject;	/* what the checks see */
	uint64_t		fLastJob;	/* under the unit's lock */
protected:
	virtual void		free(void);
private:
	BCM2835V3D		*fUnit;
	bool			fCached;	/* a surface */
};

struct V3DJob {
	vc4_exec_info		exec;		/* first; see vc4_job_memory */
	BCM2835V3D		*unit;
	class V3DClient		*client;
	drm_vc4_submit_cl	args;
	V3DBuffer		**buffers;
	vc4_bo			lists, rendering;	/* pages of its own */
	uint8_t			*copy;		/* what the program sent */
	uint32_t		copy_size;
	uint64_t		number;
	V3DJob			*next;

	void	leaveCache(void) {
		for (uint32_t i = 0; i < args.bo_handle_count; i++)
			buffers[i]->leaveCache();
	}
};

class BCM2835V3D : public IOService {
	OSDeclareDefaultStructors(BCM2835V3D)
public:
	virtual bool	start(IOService *provider);
	virtual IOReturn	newUserClient(task_t task, void *security_id,
			    UInt32 type, OSDictionary *properties,
			    IOUserClient **handler);

	bool		takePages(uint32_t size, vc4_bo *object);
	void		givePages(vc4_bo *object);
	void		info(uint64_t *values);
	IOReturn	submit(class V3DClient *client,
			    const drm_vc4_submit_cl *args, uint64_t *number);
	IOReturn	wait(uint64_t number, uint64_t microseconds);
	uint64_t	lastJob(V3DBuffer *buffer);

private:
	bool		powerOn(void);
	void		reset(void);
	void		restart(void);
	bool		run(uint32_t list, uint32_t start, uint32_t end);
	bool		test(void);
	bool		openPool(void);

	IOReturn	prepare(V3DJob *job);
	void		discard(V3DJob *job);
	static void	interrupt(void *self);
	static void	worker(void *self, wait_result_t);
	bool		pass(uint32_t list, uint32_t start, uint32_t end);

	uint32_t		fClock;
	IOLock			*fLock;
	uint8_t			*fPoolStart;
	uint32_t		fPoolBus, fPoolPages, fPoolFree, fPoolNext;
	uint8_t			fUsed[POOL_PAGES / 8];
	vc4_bo			fBinning;
	V3DJob			*fFirst, **fLast;
	uint32_t		fQueued;
	uint64_t		fNumber, fDone;	/* handed out, finished */
	volatile uint32_t	fEvents;	/* interrupts since the start */
};

class V3DClient : public IOUserClient {
	OSDeclareDefaultStructors(V3DClient)
public:
	virtual bool		initWithTask(task_t task, void *security_id,
				    UInt32 type);
	virtual bool		start(IOService *provider);
	virtual void		free(void);
	virtual IOReturn	clientClose(void);
	virtual IOReturn	clientMemoryForType(UInt32 type,
				    IOOptionBits *options,
				    IOMemoryDescriptor **memory);
	virtual IOReturn	externalMethod(uint32_t selector,
				    IOExternalMethodArguments *args,
				    IOExternalMethodDispatch *dispatch,
				    OSObject *target, void *reference);

	V3DBuffer		*buffer(uint32_t handle);	/* retained */
	volatile SInt32		fFailures;

private:
	uint32_t		add(V3DBuffer *buffer);
	IOReturn		closeHandle(uint32_t handle);
	IOReturn		createShader(user_addr_t code, uint64_t size,
				    uint32_t *handle);
	void			closeAll(void);

	task_t			fTask;
	BCM2835V3D		*fUnit;
	IOLock			*fLock;
	V3DBuffer		**fBuffers;
	uint32_t		fSize;		/* of fBuffers */
	bool			fClosed;
};

#define super IOService
OSDefineMetaClassAndStructors(BCM2835V3D, IOService)

int	vc4_debug;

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
	/*
	 * The firmware listens to V3D's interrupt too, and stops answering for
	 * good at the first one that isn't its own. With it goes the slowing
	 * down when the chip gets too hot. (Linux has the firmware do this,
	 * by mask_gpu_interrupt0=0x400 in config.txt.)
	 */
	VPU_INT_MASK1 &= ~VPU_INT_V3D;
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

/* Memory for the checks. */
struct AllocHeader {
	uint32_t	size, unused;
};

void *
vc4_alloc(void *old, size_t size)
{
	AllocHeader *h;
	uint32_t kept = 0;

	if (size > (16u << 20))
		return NULL;
	h = (AllocHeader *)IOMalloc(size + sizeof(*h));
	if (h == NULL)
		return NULL;
	if (old != NULL) {
		kept = ((AllocHeader *)old)[-1].size;
		if (kept > size)
			kept = size;
		bcopy(old, h + 1, kept);
		vc4_free(old);
	}
	bzero((uint8_t *)(h + 1) + kept, size - kept);
	h->size = size;
	return h + 1;
}

void
vc4_free(void *p)
{
	AllocHeader *h = (AllocHeader *)p - 1;

	if (p != NULL)
		IOFree(h, h->size + sizeof(*h));
}

struct drm_gem_cma_object *
vc4_job_memory(struct vc4_exec_info *exec, uint32_t size)
{
	V3DJob *job = (V3DJob *)exec;

	return job->unit->takePages(size, &job->rendering) ?
	    &job->rendering.base : NULL;
}

/* The pool. */
bool
BCM2835V3D::openPool(void)
{
	uint32_t size, physical;

	for (size = POOL_BYTES; size >= POOL_LEAST; size /= 2) {
		fPoolStart = (uint8_t *)arm_contiguous_memory(size, &physical);
		if (fPoolStart != NULL)
			break;
	}
	if (fPoolStart == NULL)
		return false;
	fPoolBus = BUS_RAM | physical;
	fPoolPages = fPoolFree = size / PAGE_SIZE;
	/*
	 * The binner's memory must not cross 256 MB: the tiles' lists keep the
	 * top four bits of their addresses.
	 */
	do {
		if (!takePages(BIN_BYTES + SPILL_BYTES, &fBinning))
			return false;
	} while (fBinning.base.paddr >> 28 !=
	    (fBinning.base.paddr + BIN_BYTES + SPILL_BYTES - 1) >> 28);
	return true;
}

bool
BCM2835V3D::takePages(uint32_t size, vc4_bo *object)
{
	uint32_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
	uint32_t i, looked, run = 0;
	uint32_t base = fPoolBus / PAGE_SIZE;
	/* From 64 KB on, where the pmap can use large pages. */
	uint32_t align = pages >= 16 ? 15 : 0;

	if (size == 0 || size > fPoolPages * PAGE_SIZE)
		return false;
	IOLockLock(fLock);
	/* On from the last piece, once around, without crossing the end. */
	for (i = fPoolNext, looked = 0; looked < fPoolPages + pages + align;
	    looked++) {
		if (i == fPoolPages) {
			i = 0;
			run = 0;
		}
		if ((fUsed[i / 8] >> (i % 8) & 1) ||
		    (run == 0 && ((base + i) & align) != 0))
			run = 0;
		else
			run++;
		i++;
		if (run == pages)
			break;
	}
	if (run != pages) {
		IOLockUnlock(fLock);
		return false;
	}
	fPoolNext = i;
	fPoolFree -= pages;
	for (i -= pages, run = 0; run < pages; run++)
		fUsed[(i + run) / 8] |= 1u << ((i + run) % 8);
	IOLockUnlock(fLock);

	object->base.base.size = pages * PAGE_SIZE;
	object->base.paddr = fPoolBus + i * PAGE_SIZE;
	object->base.vaddr = fPoolStart + i * PAGE_SIZE;
	return true;
}

void
BCM2835V3D::givePages(vc4_bo *object)
{
	uint32_t pages = object->base.base.size / PAGE_SIZE;
	uint32_t i;

	if (pages == 0)
		return;
	i = (object->base.paddr - fPoolBus) / PAGE_SIZE;
	object->base.base.size = 0;
	IOLockLock(fLock);
	for (fPoolFree += pages; pages != 0; pages--, i++)
		fUsed[i / 8] &= ~(1u << (i % 8));
	IOLockUnlock(fLock);
}

void
BCM2835V3D::info(uint64_t *values)
{
	values[0] = V3D_IDENT0;
	values[1] = V3D_IDENT1;
	values[2] = V3D_IDENT2;
	barrier();
	IOLockLock(fLock);
	values[3] = (uint64_t)fPoolPages * PAGE_SIZE;
	values[4] = (uint64_t)fPoolFree * PAGE_SIZE;
	IOLockUnlock(fLock);
}

OSDefineMetaClassAndStructors(V3DBuffer, IOGeneralMemoryDescriptor)

V3DBuffer *
V3DBuffer::create(BCM2835V3D *unit, uint32_t size)
{
	V3DBuffer *b = new V3DBuffer;

	if (b == NULL)
		return NULL;
	if (unit->takePages(size, &b->fObject))
		b->fUnit = unit;
	if (b->fUnit == NULL || !b->initWithPhysicalAddress(
	    b->fObject.base.paddr & ~BUS_RAM, b->fObject.base.base.size,
	    kIODirectionInOut)) {
		b->release();
		return NULL;
	}
	/* Nobody may see what was there; programs map it uncached. */
	bzero(b->fObject.base.vaddr, b->fObject.base.base.size);
	arm_dcache_flush_range((uint32_t)b->fObject.base.vaddr,
	    b->fObject.base.base.size);
	return b;
}

void
V3DBuffer::free(void)
{
	BCM2835V3D *unit = fUnit;
	vc4_bo object = fObject;

	/* First what maps the pages, then the pages. */
	IOGeneralMemoryDescriptor::free();
	vc4_free_validated_shader(object.validated_shader);
	if (unit != NULL)
		unit->givePages(&object);
}

/*
 * Never cached, whatever the program asks for (its flags replace those of
 * clientMemoryForType): the 3D unit does not see the processor's cache.
 * Except for surfaces, which the window server reads a lot: leaveCache().
 */
IOReturn
V3DBuffer::doMap(vm_map_t map, IOVirtualAddress *address,
    IOOptionBits options, IOByteCount offset, IOByteCount length)
{
	return IOGeneralMemoryDescriptor::doMap(map, address,
	    (options & ~kIOMapCacheMask) | (fCached ? kIOMapCopybackCache :
	    kIOMapWriteCombineCache), offset, length);
}

/* Around a job. The cache goes by physical addresses: any mapping will do. */
void
V3DBuffer::leaveCache(void)
{
	if (fCached)
		arm_dcache_flush_range((uint32_t)fObject.base.vaddr,
		    fObject.base.base.size);
}

static BCM2835V3D	*gUnit;

IOMemoryDescriptor *
v3d_surface_memory(uint32_t size, uint8_t **pixels)
{
	V3DBuffer *b = gUnit != NULL ? V3DBuffer::create(gUnit, size) : NULL;

	if (b != NULL) {
		b->setCached();
		*pixels = (uint8_t *)b->fObject.base.vaddr;
	}
	return b;
}

/* Everything a job holds; not under the lock. */
void
BCM2835V3D::discard(V3DJob *job)
{
	uint32_t i;

	if (job->buffers != NULL) {
		for (i = 0; i < job->args.bo_handle_count; i++) {
			if (job->buffers[i] != NULL)
				job->buffers[i]->release();
		}
		vc4_free(job->buffers);
	}
	vc4_free(job->exec.bo);
	vc4_free(job->copy);
	givePages(&job->lists);
	givePages(&job->rendering);
	if (job->client != NULL)
		job->client->release();
	vc4_free(job);
}

static uint32_t
align16(uint32_t n)
{
	return (n + 15) & ~15u;
}

/* Copy a job in, check it, and write its lists. */
IOReturn
BCM2835V3D::prepare(V3DJob *job)
{
	drm_vc4_submit_cl *args = &job->args;
	vc4_exec_info *exec = &job->exec;
	uint32_t *handles, records, uniforms, size, i;
	uint8_t *lists;

	if ((args->flags & ~(VC4_SUBMIT_CL_USE_CLEAR_COLOR |
	    VC4_SUBMIT_CL_FIXED_RCL_ORDER |
	    VC4_SUBMIT_CL_RCL_ORDER_INCREASING_X |
	    VC4_SUBMIT_CL_RCL_ORDER_INCREASING_Y)) != 0 || args->pad2 != 0 ||
	    args->perfmonid != 0 || args->in_sync != 0 || args->out_sync != 0)
		return kIOReturnBadArgument;
	if (args->bin_cl_size > JOB_BYTES ||
	    args->shader_rec_size > JOB_BYTES ||
	    args->uniforms_size > JOB_BYTES ||
	    args->shader_rec_count > JOB_SHADERS ||
	    args->bo_handle_count == 0 || args->bo_handle_count > JOB_BUFFERS)
		return kIOReturnBadArgument;

	exec->args = args;
	exec->bo_count = args->bo_handle_count;
	exec->bo = (drm_gem_cma_object **)vc4_alloc(NULL,
	    exec->bo_count * sizeof(exec->bo[0]));
	job->buffers = (V3DBuffer **)vc4_alloc(NULL,
	    exec->bo_count * sizeof(job->buffers[0]));
	if (exec->bo == NULL || job->buffers == NULL)
		return kIOReturnNoMemory;
	/* The handles go where the pointers will be. */
	handles = (uint32_t *)exec->bo;
	if (copyin((user_addr_t)args->bo_handles, handles,
	    exec->bo_count * sizeof(handles[0])) != 0)
		return kIOReturnVMError;
	for (i = 0; i < exec->bo_count; i++) {
		job->buffers[i] = job->client->buffer(handles[i]);
		if (job->buffers[i] == NULL)
			return kIOReturnBadArgument;
		exec->bo[i] = &job->buffers[i]->fObject.base;
	}

	if (args->bin_cl_size != 0) {
		records = align16(args->bin_cl_size);
		uniforms = records + align16(args->shader_rec_size);
		size = uniforms + align16(args->uniforms_size);
		job->copy = (uint8_t *)vc4_alloc(NULL, size +
		    args->shader_rec_count * sizeof(vc4_shader_state));
		if (job->copy == NULL || !takePages(size, &job->lists))
			return kIOReturnNoMemory;
		if (copyin((user_addr_t)args->bin_cl, job->copy,
		    args->bin_cl_size) != 0 ||
		    copyin((user_addr_t)args->shader_rec, job->copy + records,
		    args->shader_rec_size) != 0 ||
		    copyin((user_addr_t)args->uniforms, job->copy + uniforms,
		    args->uniforms_size) != 0)
			return kIOReturnVMError;
		lists = (uint8_t *)job->lists.base.vaddr;
		exec->bin_u = job->copy;
		exec->shader_rec_u = job->copy + records;
		exec->shader_rec_v = lists + records;
		exec->shader_rec_p = job->lists.base.paddr + records;
		exec->shader_rec_size = args->shader_rec_size;
		exec->uniforms_u = job->copy + uniforms;
		exec->uniforms_v = lists + uniforms;
		exec->uniforms_p = job->lists.base.paddr + uniforms;
		exec->uniforms_size = args->uniforms_size;
		exec->shader_state = (vc4_shader_state *)(job->copy + size);
		exec->shader_state_size = args->shader_rec_count;
		exec->bin_memory = fBinning.base.paddr;
		exec->bin_memory_size = BIN_BYTES;
		exec->ct0ca = job->lists.base.paddr;
		if (vc4_validate_bin_cl(lists, exec->bin_u, exec) != 0 ||
		    vc4_validate_shader_recs(exec) != 0)
			return kIOReturnBadArgument;
		arm_dcache_clean_range((uint32_t)lists, size);
		vc4_free(job->copy);
		job->copy = NULL;
	}
	i = vc4_get_rcl(exec);
	if (i != 0)
		return i == (uint32_t)-ENOMEM ? kIOReturnNoMemory :
		    kIOReturnBadArgument;
	arm_dcache_clean_range((uint32_t)job->rendering.base.vaddr,
	    exec->ct1ea - exec->ct1ca);
	return kIOReturnSuccess;
}

IOReturn
BCM2835V3D::submit(V3DClient *client, const drm_vc4_submit_cl *args,
    uint64_t *number)
{
	V3DJob *job = (V3DJob *)vc4_alloc(NULL, sizeof(*job));
	IOReturn err;
	uint32_t i;

	if (job == NULL)
		return kIOReturnNoMemory;
	job->unit = this;
	job->args = *args;
	client->retain();
	job->client = client;
	err = prepare(job);
	if (err != kIOReturnSuccess) {
		discard(job);
		return err;
	}
	IOLockLock(fLock);
	while (fQueued >= QUEUE_MAX) {
		if (IOLockSleep(fLock, &fDone, THREAD_ABORTSAFE) !=
		    THREAD_AWAKENED && fQueued >= QUEUE_MAX) {
			IOLockUnlock(fLock);
			discard(job);
			return kIOReturnAborted;
		}
	}
	*number = job->number = ++fNumber;
	for (i = 0; i < job->exec.bo_count; i++)
		job->buffers[i]->fLastJob = job->number;
	*fLast = job;
	fLast = &job->next;
	fQueued++;
	IOLockWakeup(fLock, &fFirst, true);
	IOLockUnlock(fLock);
	return kIOReturnSuccess;
}

IOReturn
BCM2835V3D::wait(uint64_t number, uint64_t microseconds)
{
	IOReturn err = kIOReturnSuccess;
	AbsoluteTime deadline;
	int result;

	if (microseconds > 3600000000ull)
		microseconds = 3600000000ull;
	clock_interval_to_deadline((uint32_t)(microseconds / 1000 + 1),
	    kMillisecondScale, &deadline);
	IOLockLock(fLock);
	if (number > fNumber)
		err = kIOReturnBadArgument;
	while (err == kIOReturnSuccess && fDone < number) {
		if (microseconds == 0) {
			err = kIOReturnTimeout;
			break;
		}
		result = IOLockSleepDeadline(fLock, &fDone, deadline,
		    THREAD_ABORTSAFE);
		if (fDone >= number)
			break;
		if (result == THREAD_TIMED_OUT)
			err = kIOReturnTimeout;
		else if (result != THREAD_AWAKENED)
			err = kIOReturnAborted;
	}
	IOLockUnlock(fLock);
	return err;
}

uint64_t
BCM2835V3D::lastJob(V3DBuffer *buffer)
{
	uint64_t number;

	IOLockLock(fLock);
	number = buffer->fLastJob;
	IOLockUnlock(fLock);
	return number;
}

/* Note what happened, for the thread. Runs with interrupts off. */
void
BCM2835V3D::interrupt(void *arg)
{
	BCM2835V3D *self = (BCM2835V3D *)arg;
	uint32_t events;

	barrier();
	events = V3D_INTCTL & V3D_INTENA;
	V3D_INTCTL = events;
	/* This one stays until there is memory. */
	if (events & INT_NO_MEMORY)
		V3D_INTDIS = INT_NO_MEMORY;
	barrier();
	if (events != 0) {
		self->fEvents |= events;
		thread_wakeup((event_t)&self->fEvents);
	}
}

/* Run a list, and sleep until its pass is over. */
bool
BCM2835V3D::pass(uint32_t list, uint32_t start, uint32_t end)
{
	uint32_t wanted = list == 0 ? INT_SORTED : INT_DRAWN;
	uint32_t at = 0, now;
	const char *why = NULL;

	barrier();
	V3D_INTDIS = INT_ALL;
	V3D_INTCTL = INT_ALL;
	fEvents = 0;
	V3D_L2CACTL = L2_CLEAR;
	V3D_SLCACTL = SLICES_CLEAR;
	if (list == 0) {
		V3D_BPOA = fBinning.base.paddr + BIN_BYTES;
		V3D_BPOS = SPILL_BYTES;
	}
	V3D_INTENA = list == 0 ? wanted | INT_NO_MEMORY : wanted;
	V3D_CTCA(list) = start;
	V3D_CTEA(list) = end;
	barrier();
	while (why == NULL) {
		assert_wait_timeout((event_t)&fEvents, THREAD_UNINT, HANG_MS,
		    1000 * NSEC_PER_USEC);
		if (fEvents != 0) {
			clear_wait(current_thread(), THREAD_AWAKENED);
		} else if (thread_block(THREAD_CONTINUE_NULL) ==
		    THREAD_TIMED_OUT && fEvents == 0) {
			barrier();
			now = V3D_CTCA(list);
			if (V3D_CTCS(list) & CT_ERROR)
				why = "is wrong";
			else if (now == at)
				why = "hangs";
			at = now;
			continue;
		}
		if (fEvents & wanted)
			break;
		barrier();
		if ((fEvents & INT_NO_MEMORY) && (V3D_PCS & PCS_NO_MEMORY))
			why = "needs too much memory";
		else
			(void)OSBitAndAtomic(~INT_NO_MEMORY, &fEvents);
	}
	if (why != NULL) {
		IOLog("BCM2835V3D: a job %s: list %u at 0x%x of 0x%x to 0x%x, "
		    "status 0x%x, pipeline 0x%x, errors 0x%x\n", why, list,
		    V3D_CTCA(list), start, end, V3D_CTCS(list), V3D_PCS,
		    V3D_ERRSTAT);
		restart();
	}
	barrier();
	return why == NULL;
}

/* After a hang only turning it off helps. */
static void
clockRuns(bool runs)
{
	uint32_t began = pe_arm_now_us();
	uint32_t control = CM_V3DCTL & 0xFFFFFF & ~CM_BUSY;

	CM_V3DCTL = PM_PASSWORD | (runs ? control | CM_ENABLE :
	    control & ~CM_ENABLE);
	barrier();
	while (!(CM_V3DCTL & CM_BUSY) == runs &&
	    pe_arm_now_us() - began < 1000)
		;
	barrier();
}

void
BCM2835V3D::restart(void)
{
	uint32_t i;

	/*
	 * Off the bus the unit can still raise its interrupt, and interrupt()
	 * could not see why or stop it: it would be called for ever.
	 */
	arm_irq_disable1(BCM2835_IRQ_V3D);
	V3D_INTDIS = INT_ALL;
	barrier();
	/* Off the bus, both ways, so that the reset can't cut an access short. */
	for (i = 0; i < 2; i++) {
		uint32_t began = pe_arm_now_us();

		ASB_V3D(i) = PM_PASSWORD | (ASB_V3D(i) & 0xFFFFFF) | ASB_STOP;
		while (!(ASB_V3D(i) & ASB_STOPPED) &&
		    pe_arm_now_us() - began < 1000)
			;
	}
	barrier();
	/*
	 * The reset must begin and end while the clock stands still. With the
	 * clock running, about one restart in twelve left the unit in a state
	 * where the next job never finished, or its interrupt never went away.
	 */
	clockRuns(false);
	PM_GRAFX = PM_PASSWORD | (PM_GRAFX & 0xFFFFFF & ~PM_V3D_RUNS);
	barrier();
	clockRuns(true);
	IODelay(20);
	clockRuns(false);
	PM_GRAFX = PM_PASSWORD | (PM_GRAFX & 0xFFFFFF) | PM_V3D_RUNS;
	barrier();
	clockRuns(true);
	IODelay(20);
	for (i = 2; i-- > 0; ) {
		uint32_t began = pe_arm_now_us();

		ASB_V3D(i) = PM_PASSWORD | (ASB_V3D(i) & 0xFFFFFF & ~ASB_STOP);
		while ((ASB_V3D(i) & ASB_STOPPED) &&
		    pe_arm_now_us() - began < 1000)
			;
	}
	barrier();
	if (V3D_IDENT0 != IDENT_V3D)
		IOLog("BCM2835V3D: the 3D unit does not come back\n");
	reset();
	arm_irq_enable1(BCM2835_IRQ_V3D);
}

void
BCM2835V3D::worker(void *arg, wait_result_t)
{
	BCM2835V3D *self = (BCM2835V3D *)arg;
	V3DJob *job;
	bool ok;

	for (;;) {
		IOLockLock(self->fLock);
		while (self->fFirst == NULL)
			(void)IOLockSleep(self->fLock, &self->fFirst,
			    THREAD_UNINT);
		job = self->fFirst;
		self->fFirst = job->next;
		if (self->fFirst == NULL)
			self->fLast = &self->fFirst;
		IOLockUnlock(self->fLock);

		job->leaveCache();
		ok = job->args.bin_cl_size == 0 ||
		    self->pass(0, job->exec.ct0ca, job->exec.ct0ea);
		ok = ok && self->pass(1, job->exec.ct1ca, job->exec.ct1ea);
		if (!ok)
			OSIncrementAtomic(&job->client->fFailures);
		/* Someone may have read the old picture meanwhile. */
		job->leaveCache();

		IOLockLock(self->fLock);
		self->fDone = job->number;
		self->fQueued--;
		IOLockWakeup(self->fLock, &self->fDone, false);
		IOLockUnlock(self->fLock);
		self->discard(job);
	}
}

IOReturn
BCM2835V3D::newUserClient(task_t task, void *security_id, UInt32 type,
    OSDictionary *properties, IOUserClient **handler)
{
	V3DClient *client = new V3DClient;

	(void)properties;
	if (client == NULL)
		return kIOReturnNoMemory;
	if (!client->initWithTask(task, security_id, type)) {
		client->release();
		return kIOReturnNoMemory;
	}
	if (!client->attach(this)) {
		client->release();
		return kIOReturnError;
	}
	if (!client->start(this)) {
		client->detach(this);
		client->release();
		return kIOReturnError;
	}
	*handler = client;
	return kIOReturnSuccess;
}

bool
BCM2835V3D::start(IOService *provider)
{
	static bool absent;		/* starting is tried again and again */
	uint32_t wanted = 0, ident;
	thread_t thread;

	if (absent || !super::start(provider))
		return false;
	if (!powerOn()) {
		absent = true;
		IOLog("BCM2835V3D: no 3D unit\n");
		return false;
	}
	vc4_debug = 0;
	(void)PE_parse_boot_argn("v3ddebug", &vc4_debug, sizeof(vc4_debug));
	fLast = &fFirst;
	fLock = IOLockAlloc();
	if (fLock == NULL || !openPool()) {
		IOLog("BCM2835V3D: no memory\n");
		absent = true;
		return false;
	}
	reset();
	ident = V3D_IDENT1;
	IOLog("BCM2835V3D: revision %u, %u slices of %u processors, %u MHz, "
	    "%u MB\n", ident & 15, ident >> 4 & 15, ident >> 8 & 15,
	    fClock / 1000000, fPoolPages / 256);
	if (PE_parse_boot_argn("v3dtest", &wanted, sizeof(wanted)) && wanted)
		(void)test();
	pe_arm_set_v3d_handler(interrupt, this);
	arm_irq_enable1(BCM2835_IRQ_V3D);
	if (kernel_thread_start_priority(worker, this, WORKER_PRIORITY,
	    &thread) != KERN_SUCCESS)
		return false;
	thread_deallocate(thread);
	gUnit = this;
	registerService();
	return true;
}

#undef super
#define super IOUserClient
OSDefineMetaClassAndStructors(V3DClient, IOUserClient)

bool
V3DClient::initWithTask(task_t task, void *security_id, UInt32 type)
{
	fTask = task;
	return super::initWithTask(task, security_id, type);
}

bool
V3DClient::start(IOService *provider)
{
	if (!super::start(provider))
		return false;
	fUnit = OSDynamicCast(BCM2835V3D, provider);
	fLock = IOLockAlloc();
	return fUnit != NULL && fLock != NULL;
}

void
V3DClient::closeAll(void)
{
	V3DBuffer **buffers;
	uint32_t i, size;

	IOLockLock(fLock);
	buffers = fBuffers;
	size = fSize;
	fBuffers = NULL;
	fSize = 0;
	fClosed = true;
	IOLockUnlock(fLock);
	for (i = 0; i < size; i++) {
		if (buffers[i] != NULL)
			buffers[i]->release();
	}
	vc4_free(buffers);
}

void
V3DClient::free(void)
{
	if (fLock != NULL) {
		closeAll();
		IOLockFree(fLock);
	}
	super::free();
}

IOReturn
V3DClient::clientClose(void)
{
	closeAll();
	terminate();
	return kIOReturnSuccess;
}

/* Handle n is fBuffers[n - 1]. */
V3DBuffer *
V3DClient::buffer(uint32_t handle)
{
	V3DBuffer *b = NULL;

	IOLockLock(fLock);
	if (handle - 1u < fSize)
		b = fBuffers[handle - 1];
	if (b != NULL)
		b->retain();
	IOLockUnlock(fLock);
	return b;
}

/* Takes over the caller's reference if it returns a handle, not 0. */
uint32_t
V3DClient::add(V3DBuffer *b)
{
	V3DBuffer **more;
	uint32_t i;

	IOLockLock(fLock);
	for (i = 0; i < fSize && fBuffers[i] != NULL; i++)
		;
	if (i == fSize) {
		more = NULL;
		if (!fClosed && fSize < CLIENT_HANDLES)
			more = (V3DBuffer **)vc4_alloc(fBuffers,
			    (fSize + 64) * sizeof(more[0]));
		if (more == NULL) {
			IOLockUnlock(fLock);
			return 0;
		}
		fBuffers = more;
		fSize += 64;
	}
	fBuffers[i] = b;
	IOLockUnlock(fLock);
	return i + 1;
}

IOReturn
V3DClient::closeHandle(uint32_t handle)
{
	V3DBuffer *b = NULL;

	IOLockLock(fLock);
	if (handle - 1u < fSize) {
		b = fBuffers[handle - 1];
		fBuffers[handle - 1] = NULL;
	}
	IOLockUnlock(fLock);
	if (b == NULL)
		return kIOReturnBadArgument;
	b->release();
	return kIOReturnSuccess;
}

IOReturn
V3DClient::createShader(user_addr_t code, uint64_t size, uint32_t *handle)
{
	V3DBuffer *b;

	if (size == 0 || size > SHADER_BYTES || (size & 7) != 0)
		return kIOReturnBadArgument;
	b = V3DBuffer::create(fUnit, (uint32_t)size);
	if (b == NULL)
		return kIOReturnNoMemory;
	if (copyin(code, b->fObject.base.vaddr, (vm_size_t)size) != 0) {
		b->release();
		return kIOReturnVMError;
	}
	b->fObject.validated_shader = vc4_validate_shader(&b->fObject.base);
	if (b->fObject.validated_shader == NULL) {
		b->release();
		return kIOReturnBadArgument;
	}
	arm_dcache_clean_range((uint32_t)b->fObject.base.vaddr,
	    (uint32_t)size);
	*handle = add(b);
	if (*handle == 0) {
		b->release();
		return kIOReturnNoMemory;
	}
	return kIOReturnSuccess;
}

IOReturn
V3DClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
    IOMemoryDescriptor **memory)
{
	V3DBuffer *b = buffer(type);

	if (b == NULL)
		return kIOReturnBadArgument;
	/* A shader stays as it was checked. */
	if (b->fObject.validated_shader != NULL) {
		b->release();
		return kIOReturnNotPermitted;
	}
	*options = kIOMapWriteCombineCache;
	*memory = b;		/* its reference goes along */
	return kIOReturnSuccess;
}

IOReturn
V3DClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args,
    IOExternalMethodDispatch *dispatch, OSObject *target, void *reference)
{
	static const struct { uint8_t in, out; } counts[] = {
		{ 0, 5 }, { 1, 2 }, { 1, 0 }, { 2, 1 }, { 0, 1 }, { 2, 0 },
		{ 2, 0 }, { 0, 1 }, { 1, 2 },
	};
	const uint64_t *in = args->scalarInput;
	uint64_t *out = args->scalarOutput;
	drm_vc4_submit_cl job;
	uint32_t handle;
	uint64_t number;
	V3DBuffer *b;
	IOReturn err;

	(void)dispatch;
	(void)target;
	(void)reference;
	if (selector >= sizeof(counts) / sizeof(counts[0]))
		return kIOReturnUnsupported;
	if (args->scalarInputCount != counts[selector].in ||
	    args->scalarOutputCount != counts[selector].out)
		return kIOReturnBadArgument;
	/* Jobs and shaders are read from the caller's memory. */
	if (current_task() != fTask)
		return kIOReturnNotPermitted;

	switch (selector) {
	case V3D_CALL_INFO:
		fUnit->info(out);
		return kIOReturnSuccess;
	case V3D_CALL_CREATE:
		if (in[0] == 0 || in[0] > POOL_BYTES)
			return kIOReturnBadArgument;
		b = V3DBuffer::create(fUnit, (uint32_t)in[0]);
		if (b == NULL)
			return kIOReturnNoMemory;
		out[1] = b->fObject.base.base.size;
		handle = add(b);
		if (handle == 0) {
			b->release();
			return kIOReturnNoMemory;
		}
		out[0] = handle;
		return kIOReturnSuccess;
	case V3D_CALL_CLOSE:
		return closeHandle((uint32_t)in[0]);
	case V3D_CALL_CREATE_SHADER:
		err = createShader((user_addr_t)in[0], in[1], &handle);
		if (err == kIOReturnSuccess)
			out[0] = handle;
		return err;
	case V3D_CALL_SUBMIT:
		if (args->structureInput == NULL ||
		    args->structureInputSize != sizeof(job))
			return kIOReturnBadArgument;
		bcopy(args->structureInput, &job, sizeof(job));
		return fUnit->submit(this, &job, &out[0]);
	case V3D_CALL_WAIT_JOB:
		return fUnit->wait(in[0], in[1]);
	case V3D_CALL_WAIT_MEMORY:
		b = buffer((uint32_t)in[0]);
		if (b == NULL)
			return kIOReturnBadArgument;
		number = fUnit->lastJob(b);
		b->release();
		return fUnit->wait(number, in[1]);
	case V3D_CALL_OPEN_SURFACE: {
		IOCoreSurface *s = IOCoreSurface::lookup((uint32_t)in[0]);

		if (s == NULL)
			return kIOReturnNotFound;
		b = OSDynamicCast(V3DBuffer, s->memory);
		if (b != NULL)
			b->retain();
		s->drop();
		if (b == NULL)
			return kIOReturnUnsupported;
		out[1] = b->fObject.base.base.size;
		handle = add(b);
		if (handle == 0) {
			b->release();
			return kIOReturnNoMemory;
		}
		out[0] = handle;
		return kIOReturnSuccess;
	}
	case V3D_CALL_FAILURES:
		out[0] = (uint32_t)fFailures;
		return kIOReturnSuccess;
	}
	return kIOReturnUnsupported;
}
