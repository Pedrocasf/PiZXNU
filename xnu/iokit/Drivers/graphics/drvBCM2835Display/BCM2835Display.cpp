/*
 * PiZXNU: the Pi's display, as iOS expects to find one.
 *
 * iOS draws with its own window server and hands finished pictures to a
 * service of class IOMobileFramebuffer: "from the next frame on, show surface
 * 12 here and surface 15 there". The class was in a driver Apple never
 * published; the calls here were worked out from what iOS sends. Our service
 * is an AppleM2CLCD, the display of the iPod touch 2G, whose window server
 * draws in software when there is no graphics chip.
 *
 * The picture ends up in a framebuffer that the GPU's firmware sets up and
 * scales to the HDMI screen. Pictures are copied into it, so what a process
 * draws later never shows by accident, and memory need not be contiguous.
 *
 * For an app in landscape the picture is turned on its way there, and the
 * framebuffer gets another shape, so that it fills the screen.
 *
 * A PC can ask for the picture too (pexpert/arm/console_screen.h). While it
 * does, a thread sends the tiles that changed since they were last sent.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/zlib.h>
#include <pexpert/arm/console_screen.h>

#include "BCM2835Display.h"
#include "IOCoreSurface.h"

extern "C" kern_return_t kernel_thread_start_priority(
    thread_continue_t continuation, void *parameter, integer_t priority,
    thread_t *new_thread);
extern "C" int pe_arm_mbox_call(uint32_t *msg, uint32_t len);
extern "C" uint32_t arm_profile_pictures;

/* The screen iOS sees; that of the device its files are for. */
#define SCREEN_WIDTH		320u
#define SCREEN_HEIGHT		480u
#define SCREEN_DPI		163u
#define SCREEN_LAYERS		3
#define FRAMES_PER_SECOND	60u

/* The picture for the PC. */
#define TILE			16u
#define TILE_COLUMNS		(SCREEN_WIDTH / TILE)
#define TILE_ROWS		(SCREEN_HEIGHT / TILE)
#define TILE_BYTES		(TILE * TILE * 2)
#define COPY_BYTES		(SCREEN_WIDTH * SCREEN_HEIGHT * 2)
#define WHOLE_BYTES		(SCREEN_WIDTH * SCREEN_HEIGHT * 4)
#define KEEP			0xffffffffu
#define COPY_PRIORITY		31	/* that of an ordinary program */

/* Property mailbox tags. */
#define TAG_ALLOCATE		0x00040001u
#define TAG_GET_PHYSICAL	0x00040003u
#define TAG_GET_PITCH		0x00040008u
#define TAG_SET_PHYSICAL	0x00048003u
#define TAG_SET_VIRTUAL		0x00048004u
#define TAG_SET_DEPTH		0x00048005u
#define TAG_SET_ORDER		0x00048006u
#define TAG_SET_OFFSET		0x00048009u
#define TAG_ANSWERED		0x80000000u
#define ORDER_BGR		0u		/* blue in the lowest byte */
#define GPU_BUS_MASK		0x3FFFFFFFu

/* The structure of a "swap": what to change on the next frame. */
struct FramebufferRect {
	int32_t			x, y, width, height;
};

struct FramebufferSwap {
	uint32_t		id;
	uint32_t		surface[SCREEN_LAYERS];
	FramebufferRect		source[SCREEN_LAYERS];
	FramebufferRect		dest[SCREEN_LAYERS];
	uint32_t		changed;	/* bit n: layer n */
	uint32_t		changed2, reserved, flags;
	uint32_t		transform[SCREEN_LAYERS];
};
typedef char swap_size_check[sizeof(FramebufferSwap) == 140 ? 1 : -1];

struct DisplayLayer {
	IOCoreSurface		*surface;
	FramebufferRect		source, dest;
};

class IOMobileFramebufferUserClient;

class IOMobileFramebuffer : public IOService {
	OSDeclareAbstractStructors(IOMobileFramebuffer)
};

OSDefineMetaClassAndAbstractStructors(IOMobileFramebuffer, IOService)

class AppleM2CLCD : public IOMobileFramebuffer {
	OSDeclareDefaultStructors(AppleM2CLCD)

public:
	virtual bool		start(IOService *provider);
	virtual void		free(void);
	virtual IOReturn	newUserClient(task_t task, void *security_id,
				    UInt32 type, IOUserClient **handler);

	uint32_t		defaultSurface(void);
	uint32_t		beginSwap(void);
	IOReturn		endSwap(const FramebufferSwap *swap);
	IOReturn		showSurface(uint32_t layer, uint32_t surface);
	void			setPower(bool on);
	void			addClient(IOMobileFramebufferUserClient *client);
	void			removeClient(IOMobileFramebufferUserClient *client);
	void			startTicking(void);
	void			chooseTurn(uint32_t mode, uint32_t app);

private:
	IOLock			*fLock;		/* layers and framebuffer */
	IOLock			*fClientLock;	/* clients and ticking */
	IOMemoryMap		*fMap;
	uint8_t			*fPixels;	/* the screen's top left, or NULL */
	uint32_t		fScreenWidth, fScreenHeight;	/* shape, or 0 */
	uint32_t		fTurnMode;	/* DISPLAY_TURN_..., or fixed */
	uint32_t		fAppTurn, fTurn;	/* quarters, clockwise */
	uint32_t		*fWhole;	/* a picture to be turned */
	uint32_t		fPitch;
	uint32_t		*fRow;		/* one row being put together */
	DisplayLayer		fLayers[SCREEN_LAYERS];
	IOCoreSurface		*fDefault;
	uint32_t		fSwapID;
	uint32_t		fTransforms;	/* kinds already warned about */
	bool			fOn;

	IOMobileFramebufferUserClient *fClients;
	thread_call_t		fTick;
	uint64_t		fFrame;		/* length, in clock units */
	uint64_t		fNext;
	bool			fTicking;

	/* The picture for the PC; fWanted is set by an interrupt. */
	volatile int		fWanted;
	volatile bool		fWantAll;
	bool			fCopying;	/* the rest is under fLock */
	uint16_t		*fCopy;		/* the newest picture */
	uint32_t		fChanged[TILE_ROWS];	/* a bit for each tile */
	/* The thread's own: the picture it is sending. */
	uint16_t		*fSent;
	uint32_t		fToSend[TILE_ROWS];
	uint32_t		fSentTurn;
	uint8_t			*fPart, *fTiles;
	z_stream		fPacker;

	void			copyRow(uint32_t y);
	bool			startCopying(void);
	uint32_t		takeTiles(void);
	void			sendCopies(void);
	static void		sender(void *self, wait_result_t);
	static void		pictureWanted(void *self, int wanted);

	bool			openFramebuffer(uint32_t turn);
	void			turnPicture(const uint8_t *from, uint32_t pitch);
	bool			setLayer(uint32_t layer, uint32_t surface,
				    const FramebufferRect *source,
				    const FramebufferRect *dest);
	const uint32_t		*plainRow(uint32_t y);
	void			draw(void);
	void			drawLayerRow(const DisplayLayer *l, uint32_t y,
				    bool blend);
	static void		tick(thread_call_param_t self, thread_call_param_t);
	void			frame(void);
};

/* ---- One process's connection ---- */

enum {
	kFramebufferSwapSurface = 1, kFramebufferWaitSurface,
	kFramebufferGetLayerDefaultSurface, kFramebufferSwapBegin,
	kFramebufferSwapEnd, kFramebufferSwapWait, kFramebufferGetID,
	kFramebufferGetDisplaySize, kFramebufferSetVSync,
	kFramebufferRequestPowerChange = 12,
	kFramebufferIsMainDisplay = 18,
	kFramebufferGetDotPitch = 28,
	kFramebufferGetDisplayArea = 29,
};

class IOMobileFramebufferUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IOMobileFramebufferUserClient)

public:
	IOMobileFramebufferUserClient *fNext;	/* the display's list */

	virtual bool		start(IOService *provider);
	virtual void		stop(IOService *provider);
	virtual IOReturn	clientClose(void);
	virtual void		free(void);
	virtual IOReturn	registerNotificationPort(mach_port_t port,
				    UInt32 type, io_user_reference_t refcon);
	virtual IOReturn	externalMethod(uint32_t selector,
				    IOExternalMethodArguments *args,
				    IOExternalMethodDispatch *dispatch,
				    OSObject *target, void *reference);

	/* Tells the process a frame began. False if it does not want to know. */
	bool			frame(uint64_t now, uint64_t length);

private:
	AppleM2CLCD		*fDisplay;
	IOLock			*fLock;
	mach_port_t		fPort;
	uint32_t		fCallback, fRefcon;
	uint32_t		fRefused;	/* calls already warned about */
};

OSDefineMetaClassAndStructors(IOMobileFramebufferUserClient, IOUserClient)
#define super IOUserClient

bool
IOMobileFramebufferUserClient::start(IOService *provider)
{
	fDisplay = OSDynamicCast(AppleM2CLCD, provider);
	fLock = IOLockAlloc();
	if (fDisplay == NULL || fLock == NULL || !super::start(provider))
		return false;
	fDisplay->addClient(this);
	return true;
}

void
IOMobileFramebufferUserClient::stop(IOService *provider)
{
	if (fDisplay != NULL)
		fDisplay->removeClient(this);
	super::stop(provider);
}

IOReturn
IOMobileFramebufferUserClient::clientClose(void)
{
	fDisplay->removeClient(this);
	terminate();
	return kIOReturnSuccess;
}

void
IOMobileFramebufferUserClient::free(void)
{
	if (fPort != MACH_PORT_NULL)
		releaseNotificationPort(fPort);
	if (fLock != NULL)
		IOLockFree(fLock);
	super::free();
}

/* Type 0 is for frames, 1 for a cable plugged in, 2 for a checksum. */
IOReturn
IOMobileFramebufferUserClient::registerNotificationPort(mach_port_t port,
    UInt32 type, io_user_reference_t refcon)
{
	mach_port_t old = port;

	(void)refcon;
	if (port == (mach_port_t)MACH_PORT_DEAD)
		return kIOReturnBadArgument;
	if (type == 0) {
		IOLockLock(fLock);
		old = fPort;
		fPort = port;
		IOLockUnlock(fLock);
	}
	if (old != MACH_PORT_NULL)
		releaseNotificationPort(old);
	return kIOReturnSuccess;
}

bool
IOMobileFramebufferUserClient::frame(uint64_t now, uint64_t length)
{
	OSAsyncReference reference;
	uint32_t args[6];
	bool wanted;

	bzero(reference, sizeof(reference));	/* its flags are kept */

	IOLockLock(fLock);
	wanted = fPort != MACH_PORT_NULL && fCallback != 0;
	if (wanted) {
		/* Three 64-bit numbers. iOS adds the last two: next frame. */
		args[0] = args[2] = (uint32_t)now;
		args[1] = args[3] = (uint32_t)(now >> 32);
		args[4] = (uint32_t)length;
		args[5] = (uint32_t)(length >> 32);
		setAsyncReference(reference, fPort,
		    (void *)(uintptr_t)fCallback, (void *)(uintptr_t)fRefcon);
		sendAsyncResult(reference, kIOReturnSuccess, (void **)args, 6);
	}
	IOLockUnlock(fLock);
	return wanted;
}

IOReturn
IOMobileFramebufferUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch,
    OSObject *target, void *reference)
{
	const uint64_t *in = args->scalarInput;
	uint64_t *out = args->scalarOutput;
	uint32_t nin = args->scalarInputCount, nout = args->scalarOutputCount;

	(void)dispatch;
	(void)target;
	(void)reference;
	switch (selector) {
	case kFramebufferSwapSurface:
		if (nin < 2)
			return kIOReturnBadArgument;
		return fDisplay->showSurface((uint32_t)in[1], (uint32_t)in[0]);
	case kFramebufferWaitSurface:
	case kFramebufferSwapWait:
		return kIOReturnSuccess;	/* a swap is over when it returns */
	case kFramebufferGetLayerDefaultSurface:
		if (nout < 1)
			return kIOReturnBadArgument;
		out[0] = nin < 1 || in[0] == 0 ? fDisplay->defaultSurface() : 0;
		return kIOReturnSuccess;
	case kFramebufferSwapBegin:
		if (nout < 1)
			return kIOReturnBadArgument;
		out[0] = fDisplay->beginSwap();
		return kIOReturnSuccess;
	case kFramebufferSwapEnd:
		if (args->structureInput == NULL ||
		    args->structureInputSize < sizeof(FramebufferSwap))
			return kIOReturnBadArgument;
		return fDisplay->endSwap(
		    (const FramebufferSwap *)args->structureInput);
	case kFramebufferGetID:
		if (nout < 1)
			return kIOReturnBadArgument;
		out[0] = 0;
		return kIOReturnSuccess;
	case kFramebufferGetDisplaySize:
		if (nout < 2)
			return kIOReturnBadArgument;
		out[0] = SCREEN_WIDTH;
		out[1] = SCREEN_HEIGHT;
		return kIOReturnSuccess;
	case kFramebufferSetVSync:
		if (nin < 2)
			return kIOReturnBadArgument;
		IOLockLock(fLock);
		fCallback = (uint32_t)in[0];
		fRefcon = (uint32_t)in[1];
		IOLockUnlock(fLock);
		if (in[0] != 0)
			fDisplay->startTicking();
		return kIOReturnSuccess;
	case kFramebufferRequestPowerChange:
		if (nin < 1)
			return kIOReturnBadArgument;
		fDisplay->setPower(in[0] != 0);
		return kIOReturnSuccess;
	case kFramebufferIsMainDisplay:
		if (nout < 1)
			return kIOReturnBadArgument;
		out[0] = 1;
		return kIOReturnSuccess;
	case kFramebufferGetDotPitch:
		if (nout < 1)
			return kIOReturnBadArgument;
		out[0] = SCREEN_DPI;
		return kIOReturnSuccess;
	case kFramebufferGetDisplayArea: {
		float *area = (float *)args->structureOutput;
		if (area == NULL || args->structureOutputSize < 8)
			return kIOReturnBadArgument;
		/* 320x480 at 163 dots per inch, in millimetres. */
		area[0] = 49.9f;
		area[1] = 74.8f;
		args->structureOutputSize = 8;
		return kIOReturnSuccess;
	}
	default:
		/* Settings of a panel or a TV cable we do not have. */
		if (nout == 0 && args->structureOutputSize == 0)
			return kIOReturnSuccess;
		if (selector < 32 && !(fRefused & (1u << selector))) {
			fRefused |= 1u << selector;
			IOLog("AppleM2CLCD: call %u is not supported\n", selector);
		}
		return kIOReturnUnsupported;
	}
}

/* ---- The display ---- */

#undef super
#define super IOMobileFramebuffer
OSDefineMetaClassAndStructors(AppleM2CLCD, IOMobileFramebuffer)

static AppleM2CLCD	*the_display;

/*
 * Asks the firmware for a framebuffer, or for another one. It has the shape of
 * the connected screen, so that pixels stay square, and our picture, turned so
 * many quarters, is in the middle of it. With fLock held.
 */
bool
AppleM2CLCD::openFramebuffer(uint32_t turn)
{
	uint32_t query[] = { 0, 0, TAG_GET_PHYSICAL, 8, 0, 0, 0, 0 };
	uint32_t across = turn & 1 ? SCREEN_HEIGHT : SCREEN_WIDTH;
	uint32_t down = turn & 1 ? SCREEN_WIDTH : SCREEN_HEIGHT;
	uint32_t width = across, height = down;
	uint32_t base, size, x, y;
	IOMemoryDescriptor *md;

	/* Later the answer would be the shape of our own framebuffer. */
	if (fMap == NULL && fScreenWidth == 0 &&
	    pe_arm_mbox_call(query, sizeof(query)) == 0 &&
	    (query[4] & TAG_ANSWERED) && query[5] >= 64 && query[6] >= 64 &&
	    query[5] <= 8192 && query[6] <= 8192) {
		fScreenWidth = query[5];
		fScreenHeight = query[6];
	}
	if (fScreenWidth != 0) {
		if (fScreenWidth * down >= fScreenHeight * across)
			width = (down * fScreenWidth / fScreenHeight + 1) & ~1u;
		else
			height = (across * fScreenHeight / fScreenWidth + 1) &
			    ~1u;
	}
	fPixels = NULL;
	if (fMap != NULL) {
		fMap->release();
		fMap = NULL;
	}

	uint32_t msg[] = {
		0, 0,
		TAG_SET_PHYSICAL, 8, 0, width, height,		/*  2 */
		TAG_SET_VIRTUAL, 8, 0, width, height,		/*  7 */
		TAG_SET_OFFSET, 8, 0, 0, 0,			/* 12 */
		TAG_SET_DEPTH, 4, 0, 32,			/* 17 */
		TAG_SET_ORDER, 4, 0, ORDER_BGR,			/* 21 */
		TAG_ALLOCATE, 8, 0, 4096, 0,			/* 25 */
		TAG_GET_PITCH, 4, 0, 0,				/* 30 */
		0,
	};
	if (pe_arm_mbox_call(msg, sizeof(msg)) != 0) {
		IOLog("AppleM2CLCD: the firmware gave no framebuffer\n");
		return false;
	}
	width = msg[5];
	height = msg[6];
	base = msg[28] & GPU_BUS_MASK;
	size = msg[29];
	fPitch = msg[33];
	if (base == 0 || width < across || height < down ||
	    width > 8192 || height > 8192 || msg[20] != 32 ||
	    fPitch < width * 4 || size < fPitch * height) {
		IOLog("AppleM2CLCD: unusable framebuffer: %ux%u, %u bits, "
		    "%u bytes per row, %u bytes at 0x%x\n", width, height,
		    msg[20], fPitch, size, base);
		return false;
	}
	md = IOMemoryDescriptor::withPhysicalAddress(base, size,
	    kIODirectionInOut);
	if (md == NULL)
		return false;
	fMap = md->map(kIOMapWriteCombineCache);
	md->release();
	if (fMap == NULL)
		return false;

	uint8_t *all = (uint8_t *)(uintptr_t)fMap->getAddress();
	bzero(all, fPitch * height);
	x = (width - across) / 2;
	y = (height - down) / 2;
	fPixels = all + y * fPitch + x * 4;
	IOLog("AppleM2CLCD: %ux%u in a framebuffer of %ux%u at 0x%x\n",
	    across, down, width, height, base);
	return true;
}

bool
AppleM2CLCD::start(IOService *provider)
{
	OSDictionary *dict;
	AbsoluteTime frame;
	thread_t thread;

	if (!super::start(provider))
		return false;
	fLock = IOLockAlloc();
	fClientLock = IOLockAlloc();
	fRow = IONew(uint32_t, SCREEN_WIDTH);
	fTick = thread_call_allocate(tick, this);
	if (fLock == NULL || fClientLock == NULL || fRow == NULL ||
	    fTick == NULL)
		return false;
	fTurnMode = DISPLAY_TURN_AUTOMATIC;
	if (PE_parse_boot_argn("turn", &fTurnMode, sizeof(fTurnMode)) &&
	    fTurnMode > DISPLAY_TURN_AUTOMATIC)
		fTurnMode = DISPLAY_TURN_AUTOMATIC;
	if (!openFramebuffer(0))
		return false;
	clock_interval_to_absolutetime_interval(1000000 / FRAMES_PER_SECOND,
	    kMicrosecondScale, &frame);
	fFrame = AbsoluteTime_to_scalar(&frame);
	fOn = true;

	/* The window server's first picture goes here. */
	dict = OSDictionary::withCapacity(4);
	if (dict == NULL)
		return false;
	static const struct { const char *key; uint32_t value; } shape[] = {
		{ "IOSurfaceWidth", SCREEN_WIDTH },
		{ "IOSurfaceHeight", SCREEN_HEIGHT },
		{ "IOSurfacePixelFormat", SURFACE_FORMAT_BGRA },
		{ "IOSurfaceBytesPerElement", 4 },
	};
	for (uint32_t i = 0; i < sizeof(shape) / sizeof(shape[0]); i++) {
		OSNumber *n = OSNumber::withNumber(shape[i].value, 32);
		if (n != NULL) {
			dict->setObject(shape[i].key, n);
			n->release();
		}
	}
	fDefault = IOCoreSurface::create(dict);
	dict->release();
	if (fDefault == NULL)
		return false;
	if (kernel_thread_start_priority(sender, this, COPY_PRIORITY,
	    &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
		pe_arm_set_screen_handler(pictureWanted, this);
	}
	chooseTurn(fTurnMode, 0);
	the_display = this;		/* and it stays */
	registerService();
	return true;
}

void
AppleM2CLCD::free(void)
{
	if (fWhole != NULL)
		IOFree(fWhole, WHOLE_BYTES);
	for (uint32_t i = 0; i < SCREEN_LAYERS; i++) {
		if (fLayers[i].surface != NULL)
			fLayers[i].surface->drop();
	}
	if (fDefault != NULL)
		fDefault->drop();
	if (fTick != NULL)
		thread_call_free(fTick);
	if (fMap != NULL)
		fMap->release();
	if (fRow != NULL)
		IODelete(fRow, uint32_t, SCREEN_WIDTH);
	if (fClientLock != NULL)
		IOLockFree(fClientLock);
	if (fLock != NULL)
		IOLockFree(fLock);
	super::free();
}

IOReturn
AppleM2CLCD::newUserClient(task_t task, void *security_id, UInt32 type,
    IOUserClient **handler)
{
	IOMobileFramebufferUserClient *client =
	    new IOMobileFramebufferUserClient;

	if (client == NULL)
		return kIOReturnNoMemory;
	if (!client->initWithTask(task, security_id, type) ||
	    !client->attach(this)) {
		client->release();
		return kIOReturnNoMemory;
	}
	if (!client->start(this)) {
		client->detach(this);
		client->release();
		return kIOReturnError;
	}
	*handler = client;
	return kIOReturnSuccess;
}

uint32_t
AppleM2CLCD::defaultSurface(void)
{
	return fDefault->id;
}

uint32_t
AppleM2CLCD::beginSwap(void)
{
	uint32_t id;

	IOLockLock(fLock);
	if (++fSwapID == 0)
		fSwapID = 1;
	id = fSwapID;
	IOLockUnlock(fLock);
	return id;
}

/* ---- Putting the picture together ---- */

/*
 * A layer is usable if its part of the surface is inside it, and small enough
 * numbers keep the scaling below from overflowing.
 */
static bool
usable(const IOCoreSurface *s, const FramebufferRect *from,
    const FramebufferRect *to)
{
	uint32_t bytes = s->format == SURFACE_FORMAT_BGRA ? 4 : 2;

	if (s->format != SURFACE_FORMAT_BGRA &&
	    s->format != SURFACE_FORMAT_L565 && s->format != SURFACE_FORMAT_4444)
		return false;
	return s->plane_count == 0 && s->element_width == 1 &&
	    s->element_height == 1 && s->bytes_per_element == bytes &&
	    from->x >= 0 && from->y >= 0 && from->width > 0 &&
	    from->height > 0 && from->x <= 8192 && from->y <= 8192 &&
	    from->width <= 8192 && from->height <= 8192 &&
	    (uint32_t)(from->x + from->width) <= s->width &&
	    (uint32_t)(from->y + from->height) <= s->height &&
	    to->x >= -8192 && to->x <= 8192 && to->y >= -8192 &&
	    to->y <= 8192 && to->width > 0 && to->width <= 8192 &&
	    to->height > 0 && to->height <= 8192;
}

/* Puts a surface on a layer, or takes it off (surface 0). */
bool
AppleM2CLCD::setLayer(uint32_t layer, uint32_t surface,
    const FramebufferRect *source, const FramebufferRect *dest)
{
	DisplayLayer *l = &fLayers[layer];
	IOCoreSurface *s = surface != 0 ? IOCoreSurface::lookup(surface) : NULL;
	IOCoreSurface *old = l->surface;
	bool ok = surface == 0 || s != NULL;

	if (s != NULL && (!usable(s, source, dest) || s->pixels() == NULL)) {
		s->drop();
		s = NULL;
		ok = false;
	}
	l->surface = s;
	if (s != NULL) {
		l->source = *source;
		l->dest = *dest;
	}
	if (old != NULL)
		old->drop();
	return ok;
}

static inline uint32_t
to_bgra(uint32_t format, const uint8_t *row, uint32_t x)
{
	uint32_t p, r, g, b;

	if (format == SURFACE_FORMAT_BGRA)
		return ((const uint32_t *)row)[x];
	p = ((const uint16_t *)row)[x];
	if (format == SURFACE_FORMAT_4444) {
		p = (p & 0xF000) << 12 | (p & 0x0F00) << 8 | (p & 0x00F0) << 4 |
		    (p & 0x000F);
		return p * 0x11;
	}
	r = p >> 11;
	g = (p >> 5) & 0x3F;
	b = p & 0x1F;
	return 0xFF000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 |
	    (b << 3 | b >> 2);
}

/* Over, with colours already multiplied by their alpha. */
static inline uint32_t
over(uint32_t top, uint32_t below)
{
	uint32_t a = top >> 24, k, rb, g;

	if (a == 0xFF)
		return top;
	k = 256 - a - (a >> 7);
	rb = ((below & 0x00FF00FF) * k >> 8) & 0x00FF00FF;
	g = ((below & 0x0000FF00) * k >> 8) & 0x0000FF00;
	return (top + rb + g) | 0xFF000000u;
}

void
AppleM2CLCD::drawLayerRow(const DisplayLayer *l, uint32_t y, bool blend)
{
	const IOCoreSurface *s = l->surface;
	int32_t dy = (int32_t)y - l->dest.y;
	int32_t from = l->dest.x > 0 ? l->dest.x : 0;
	int32_t to = l->dest.x + l->dest.width;
	const uint8_t *row;
	uint32_t step, at;

	if (dy < 0 || dy >= l->dest.height)
		return;
	if (to > (int32_t)SCREEN_WIDTH)
		to = SCREEN_WIDTH;
	if (from >= to)
		return;
	row = l->surface->pixels() + s->offset + (l->source.y +
	    dy * l->source.height / l->dest.height) * s->bytes_per_row;

	if (l->source.width == l->dest.width && !blend &&
	    s->format == SURFACE_FORMAT_BGRA) {
		bcopy((const uint32_t *)row + l->source.x + from - l->dest.x,
		    fRow + from, (to - from) * 4);
		return;
	}
	step = ((uint32_t)l->source.width << 16) / l->dest.width;
	at = step * (uint32_t)(from - l->dest.x);
	for (int32_t x = from; x < to; x++, at += step) {
		uint32_t p = to_bgra(s->format, row, l->source.x + (at >> 16));
		fRow[x] = blend ? over(p, fRow[x]) : p;
	}
}

/* The row as it lies in a surface, if nothing has to be done to it. */
const uint32_t *
AppleM2CLCD::plainRow(uint32_t y)
{
	const DisplayLayer *l = &fLayers[0];
	const IOCoreSurface *s = l->surface;

	for (uint32_t i = 1; i < SCREEN_LAYERS; i++) {
		if (fLayers[i].surface != NULL)
			return NULL;
	}
	if (!fOn || s == NULL || s->format != SURFACE_FORMAT_BGRA ||
	    l->dest.x != 0 || l->dest.y != 0 ||
	    l->dest.width != (int32_t)SCREEN_WIDTH ||
	    l->dest.height != (int32_t)SCREEN_HEIGHT ||
	    l->source.width != l->dest.width ||
	    l->source.height != l->dest.height)
		return NULL;
	return (const uint32_t *)(l->surface->pixels() + s->offset +
	    (l->source.y + y) * s->bytes_per_row) + l->source.x;
}

/*
 * Puts a picture into the framebuffer, turned. For a quarter turn a row of the
 * screen is a column of the picture, whose pixels lie in as many cache lines,
 * so it goes 8 rows of the picture at a time.
 */
void
AppleM2CLCD::turnPicture(const uint8_t *from, uint32_t pitch)
{
	const int32_t step = (int32_t)(pitch / 4);

	if (fTurn == 2) {
		for (uint32_t y = 0; y < SCREEN_HEIGHT; y++) {
			const uint32_t *p = (const uint32_t *)(from +
			    (SCREEN_HEIGHT - 1 - y) * pitch) + SCREEN_WIDTH;
			uint32_t *to = (uint32_t *)(fPixels + y * fPitch);

			for (uint32_t x = 0; x < SCREEN_WIDTH; x++)
				*to++ = *--p;
		}
		return;
	}
	for (uint32_t x = 0; x < SCREEN_HEIGHT; x += 8) {
		/* Clockwise the lowest row comes to the left. */
		const uint32_t *row = (const uint32_t *)(from +
		    (fTurn == 1 ? SCREEN_HEIGHT - 1 - x : x) * pitch);
		int32_t next = fTurn == 1 ? -step : step;

		for (uint32_t y = 0; y < SCREEN_WIDTH; y++) {
			const uint32_t *p = row +
			    (fTurn == 1 ? y : SCREEN_WIDTH - 1 - y);
			uint32_t *to = (uint32_t *)(fPixels + y * fPitch) + x;

			to[0] = p[0];
			to[1] = p[next];
			to[2] = p[2 * next];
			to[3] = p[3 * next];
			to[4] = p[4 * next];
			to[5] = p[5 * next];
			to[6] = p[6 * next];
			to[7] = p[7 * next];
		}
	}
}

/* Changes how to choose, or the app's own turn; the other is KEEP. */
void
AppleM2CLCD::chooseTurn(uint32_t mode, uint32_t app)
{
	uint32_t turn;

	IOLockLock(fLock);
	if (mode != KEEP)
		fTurnMode = mode;
	if (app != KEEP)
		fAppTurn = app;
	turn = fTurnMode < DISPLAY_TURN_AUTOMATIC ? fTurnMode : fAppTurn;
	if (turn != 0 && fWhole == NULL) {
		fWhole = (uint32_t *)IOMalloc(WHOLE_BYTES);
		if (fWhole == NULL)
			turn = 0;
	}
	if (turn != fTurn) {
		uint32_t old = fTurn;

		fTurn = turn;
		if (((turn ^ old) & 1) && !openFramebuffer(turn)) {
			fTurn = old;
			(void)openFramebuffer(old);
		}
		draw();
		/* The PC has to know, even if no pixel is new. */
		for (uint32_t i = 0; i < TILE_ROWS; i++)
			fChanged[i] = (1u << TILE_COLUMNS) - 1;
	}
	IOLockUnlock(fLock);
}

extern "C" void
bcm2835_display_set_turn(uint32_t turn)
{
	if (the_display != NULL && turn <= DISPLAY_TURN_AUTOMATIC)
		the_display->chooseTurn(turn, KEEP);
}

extern "C" void
bcm2835_display_app_turned(uint32_t orientation)
{
	/* With 3 the top is at the left edge, with 4 at the right one. */
	static const uint8_t turns[] = { 0, 0, 2, 1, 3 };

	if (the_display != NULL && orientation < sizeof(turns))
		the_display->chooseTurn(KEEP, turns[orientation]);
}

void
AppleM2CLCD::draw(void)
{
	const uint32_t *plain = fTurn != 0 && !fCopying ? plainRow(0) : NULL;

	if (fPixels == NULL)
		return;			/* the firmware gave none */
	if (plain != NULL) {
		turnPicture((const uint8_t *)plain,
		    fLayers[0].surface->bytes_per_row);
		return;
	}
	for (uint32_t y = 0; y < SCREEN_HEIGHT; y++) {
		const uint32_t *row = fCopying || fTurn != 0 ? NULL :
		    plainRow(y);
		void *to = fTurn != 0 ? (void *)(fWhole + y * SCREEN_WIDTH) :
		    fPixels + y * fPitch;

		if (row != NULL) {
			bcopy(row, to, SCREEN_WIDTH * 4);
			continue;
		}
		bzero(fRow, SCREEN_WIDTH * 4);
		for (uint32_t i = 0; fOn && i < SCREEN_LAYERS; i++) {
			if (fLayers[i].surface != NULL)
				drawLayerRow(&fLayers[i], y, i != 0);
		}
		bcopy(fRow, to, SCREEN_WIDTH * 4);
		if (fCopying)
			copyRow(y);
	}
	if (fTurn != 0)
		turnPicture((const uint8_t *)fWhole, SCREEN_WIDTH * 4);
	if (fCopying)
		thread_wakeup((event_t)&fWanted);
}

IOReturn
AppleM2CLCD::endSwap(const FramebufferSwap *swap)
{
	bool ok = true;
	IOLockLock(fLock);
	for (uint32_t i = 0; i < SCREEN_LAYERS; i++) {
		if (!(swap->changed & (1u << i)))
			continue;
		if (!setLayer(i, swap->surface[i], &swap->source[i],
		    &swap->dest[i]))
			ok = false;
		if (swap->surface[i] != 0 && swap->transform[i] != 0 &&
		    !(fTransforms & (1u << (swap->transform[i] & 31)))) {
			fTransforms |= 1u << (swap->transform[i] & 31);
			IOLog("AppleM2CLCD: turning pictures (%u) is not "
			    "supported\n", swap->transform[i]);
		}
	}
	draw();
	arm_profile_pictures++;
	IOLockUnlock(fLock);
	return ok ? kIOReturnSuccess : kIOReturnBadArgument;
}

IOReturn
AppleM2CLCD::showSurface(uint32_t layer, uint32_t surface)
{
	FramebufferRect whole = { 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT };
	bool ok;

	if (layer >= SCREEN_LAYERS)
		return kIOReturnBadArgument;
	IOLockLock(fLock);
	ok = setLayer(layer, surface, &whole, &whole);
	draw();
	IOLockUnlock(fLock);
	return ok ? kIOReturnSuccess : kIOReturnBadArgument;
}

void
AppleM2CLCD::setPower(bool on)
{
	IOLockLock(fLock);
	if (fOn != on) {
		fOn = on;
		IOLog("AppleM2CLCD: turned %s\n", on ? "on" : "off");
		draw();
	}
	IOLockUnlock(fLock);
}

/* ---- The picture for the PC ---- */

/* With interrupts off. A wakeup that comes too early is made up for by the
 * next: the PC repeats itself. */
void
AppleM2CLCD::pictureWanted(void *self, int wanted)
{
	AppleM2CLCD *me = (AppleM2CLCD *)self;

	me->fWanted = wanted != 0;
	if (wanted == 2)
		me->fWantAll = true;
	thread_wakeup((event_t)&me->fWanted);
}

/* Keeps a row of the picture, and what is new in it. */
void
AppleM2CLCD::copyRow(uint32_t y)
{
	uint16_t *to = fCopy + y * SCREEN_WIDTH;
	uint32_t changed = 0;

	for (uint32_t x = 0; x < SCREEN_WIDTH; x++) {
		uint32_t p = fRow[x];
		uint16_t q = (uint16_t)((p >> 8 & 0xF800) | (p >> 5 & 0x07E0) |
		    (p >> 3 & 0x001F));

		if (to[x] != q) {
			to[x] = q;
			changed |= 1u << (x / TILE);
		}
	}
	fChanged[y / TILE] |= changed;
}

static void *
packer_alloc(void *, uInt items, uInt size)
{
	return IOMalloc(items * size);	/* and kept for ever */
}

static void
packer_free(void *, void *)
{
}

/* The memory is only taken once a PC asks. With fLock held. */
bool
AppleM2CLCD::startCopying(void)
{
	if (fCopy == NULL) {
		uint16_t *copy = (uint16_t *)IOMalloc(COPY_BYTES);

		if (fSent == NULL)
			fSent = (uint16_t *)IOMalloc(COPY_BYTES);
		if (fPart == NULL)
			fPart = (uint8_t *)IOMalloc(PE_ARM_SCREEN_MAX);
		if (fTiles == NULL)
			fTiles = (uint8_t *)IOMalloc(PE_ARM_SCREEN_TILES *
			    TILE_BYTES);
		if (copy != NULL && fSent != NULL && fPart != NULL && fTiles != NULL) {
			fPacker.zalloc = packer_alloc;
			fPacker.zfree = packer_free;
			/* Raw, fast, and with little memory. */
			if (deflateInit2(&fPacker, 1, Z_DEFLATED, -14, 7,
			    Z_DEFAULT_STRATEGY) == Z_OK) {
				bzero(copy, COPY_BYTES);
				fCopy = copy;
			}
		}
		if (fCopy == NULL) {
			if (copy != NULL)
				IOFree(copy, COPY_BYTES);
			return false;
		}
	}
	fCopying = true;
	draw();
	for (uint32_t i = 0; i < TILE_ROWS; i++)
		fChanged[i] = (1u << TILE_COLUMNS) - 1;
	return true;
}

/*
 * Puts the next tiles into fPart and fTiles. All tiles of one picture go out
 * before a newer one is looked at, or the PC would see half of each.
 */
uint32_t
AppleM2CLCD::takeTiles(void)
{
	uint32_t count = 0, more = 0;
	uint8_t *to = fTiles;

	for (uint32_t tile = 0; tile < TILE_ROWS * TILE_COLUMNS; tile++) {
		uint32_t row = tile / TILE_COLUMNS, column = tile % TILE_COLUMNS;

		if (!(fToSend[row] & (1u << column)))
			continue;
		if (count == PE_ARM_SCREEN_TILES) {
			more = PE_ARM_SCREEN_MORE;
			break;
		}
		{
			const uint16_t *from = fSent +
			    row * TILE * SCREEN_WIDTH + column * TILE;

			fToSend[row] &= ~(1u << column);
			for (uint32_t y = 0; y < TILE; y++) {
				bcopy(from + y * SCREEN_WIDTH, to, TILE * 2);
				to += TILE * 2;
			}
			fPart[2 + count * 2] = (uint8_t)tile;
			fPart[3 + count * 2] = (uint8_t)(tile >> 8);
			count++;
		}
	}
	fPart[0] = (uint8_t)count;
	fPart[1] = (uint8_t)((more | fSentTurn << PE_ARM_SCREEN_TURN) >> 8);
	return count;
}

void
AppleM2CLCD::sendCopies(void)
{
	bool more = false;

	for (;;) {
		uint32_t count = 0, length;

		IOLockLock(fLock);
		if (!fWanted) {
			fCopying = false;
		} else if (fWantAll) {
			fWantAll = false;
			if (!startCopying())
				fWanted = 0;
			more = false;
		}
		if (fCopying && !more) {
			bcopy(fCopy, fSent, COPY_BYTES);
			bcopy(fChanged, fToSend, sizeof(fToSend));
			bzero(fChanged, sizeof(fChanged));
			fSentTurn = fTurn;
		}
		if (fCopying)
			count = takeTiles();
		more = count != 0 && (fPart[1] & (PE_ARM_SCREEN_MORE >> 8));
		if (count == 0) {
			assert_wait((event_t)&fWanted, THREAD_UNINT);
			IOLockUnlock(fLock);
			thread_block(THREAD_CONTINUE_NULL);
			continue;
		}
		IOLockUnlock(fLock);

		length = 2 + count * 2;
		(void)deflateReset(&fPacker);
		fPacker.next_in = fTiles;
		fPacker.avail_in = count * TILE_BYTES;
		fPacker.next_out = fPart + length;
		fPacker.avail_out = PE_ARM_SCREEN_MAX - length;
		if (deflate(&fPacker, Z_FINISH) != Z_STREAM_END)
			continue;	/* cannot be: there is room for any tiles */
		length = PE_ARM_SCREEN_MAX - fPacker.avail_out;
		while (fWanted && !pe_arm_screen_send(fPart, length))
			IOSleep(5);
	}
}

void
AppleM2CLCD::sender(void *self, wait_result_t)
{
	((AppleM2CLCD *)self)->sendCopies();
}

/* ---- Frames ---- */

void
AppleM2CLCD::addClient(IOMobileFramebufferUserClient *client)
{
	IOLockLock(fClientLock);
	client->fNext = fClients;
	fClients = client;
	IOLockUnlock(fClientLock);
}

void
AppleM2CLCD::removeClient(IOMobileFramebufferUserClient *client)
{
	IOMobileFramebufferUserClient **p;

	IOLockLock(fClientLock);
	for (p = &fClients; *p != NULL && *p != client; p = &(*p)->fNext)
		;
	if (*p != NULL)
		*p = client->fNext;
	IOLockUnlock(fClientLock);
}

/* The clock only runs while someone asks for it. */
void
AppleM2CLCD::startTicking(void)
{
	IOLockLock(fClientLock);
	if (!fTicking) {
		fTicking = true;
		fNext = mach_absolute_time() + fFrame;
		thread_call_enter_delayed(fTick, *(AbsoluteTime *)&fNext);
	}
	IOLockUnlock(fClientLock);
}

void
AppleM2CLCD::tick(thread_call_param_t self, thread_call_param_t)
{
	((AppleM2CLCD *)self)->frame();
}

void
AppleM2CLCD::frame(void)
{
	IOMobileFramebufferUserClient *c;
	uint64_t now = mach_absolute_time();
	bool wanted = false;

	IOLockLock(fClientLock);
	for (c = fClients; c != NULL; c = c->fNext)
		wanted |= c->frame(now, fFrame);
	fTicking = wanted;
	if (wanted) {
		fNext += fFrame;
		if (fNext <= now)
			fNext = now + fFrame;
		thread_call_enter_delayed(fTick, *(AbsoluteTime *)&fNext);
	}
	IOLockUnlock(fClientLock);
}
