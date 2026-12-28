/*
 * PiZXNU: pictures shared between processes and the display. See
 * IOCoreSurface.h.
 */
#include "IOCoreSurface.h"

#include <IOKit/IOUserClient.h>
#include <libkern/OSAtomic.h>
#include <libkern/c++/OSContainers.h>
#include <libkern/c++/OSUnserialize.h>

#define SURFACE_MAX_SIDE	8192u
#define SURFACE_MAX_ROW		(SURFACE_MAX_SIDE * 8)
#define SURFACE_MAX_BYTES	(64u << 20)
#define SURFACE_XML_MAX		(1u << 20)

/* ---- Surfaces ---- */

OSDefineMetaClassAndStructors(IOCoreSurface, OSObject)
#define super OSObject

static IOLock		*gTableLock;
static IOCoreSurface	*gSurfaces;
static uint32_t		gLastID;

void
IOCoreSurface::lock_table(void)
{
	if (gTableLock == NULL) {
		IOLock *lock = IOLockAlloc();
		if (lock != NULL && !OSCompareAndSwapPtr(NULL, lock, &gTableLock))
			IOLockFree(lock);
	}
	IOLockLock(gTableLock);
}

void
IOCoreSurface::unlock_table(void)
{
	IOLockUnlock(gTableLock);
}

static uint32_t
number(OSDictionary *dict, const char *key, uint32_t missing)
{
	OSNumber *n = OSDynamicCast(OSNumber, dict->getObject(key));
	return n != NULL ? n->unsigned32BitValue() : missing;
}

static uint32_t
element_size(uint32_t format)
{
	switch (format) {
	case SURFACE_FORMAT_BGRA:
		return 4;
	case SURFACE_FORMAT_L565:
	case SURFACE_FORMAT_4444:
		return 2;
	default:
		return 1;
	}
}

/* offset + rows * bytes_per_row fits in size, and a row fits its pixels. */
static bool
fits(uint32_t offset, uint32_t rows, uint32_t bytes_per_row, uint32_t size)
{
	return (uint64_t)offset + (uint64_t)rows * bytes_per_row <= size;
}

bool
IOCoreSurface::read_planes(OSArray *list)
{
	plane_count = list->getCount();
	if (plane_count > SURFACE_MAX_PLANES)
		return false;
	if (plane_count == 0)
		return true;
	planes = IONew(SurfacePlane, plane_count);
	if (planes == NULL)
		return false;
	bzero(planes, plane_count * sizeof(SurfacePlane));
	for (uint32_t i = 0; i < plane_count; i++) {
		OSDictionary *d = OSDynamicCast(OSDictionary, list->getObject(i));
		SurfacePlane *p = &planes[i];
		if (d == NULL)
			return false;
		p->width = number(d, "IOSurfacePlaneWidth", 0);
		p->height = number(d, "IOSurfacePlaneHeight", 0);
		p->bytes_per_row = number(d, "IOSurfacePlaneBytesPerRow", 0);
		p->offset = number(d, "IOSurfacePlaneOffset", 0);
		p->base = number(d, "IOSurfacePlaneBase", p->offset);
		p->bytes_per_element = number(d, "IOSurfacePlaneBytesPerElement", 1);
		p->element_width = number(d, "IOSurfacePlaneElementWidth", 1);
		p->element_height = number(d, "IOSurfacePlaneElementHeight", 1);
		if (p->width > SURFACE_MAX_SIDE || p->height > SURFACE_MAX_SIDE ||
		    p->bytes_per_row > SURFACE_MAX_ROW)
			return false;
		p->size = number(d, "IOSurfacePlaneSize",
		    p->bytes_per_row * p->height);
	}
	return true;
}

static void
put_number(OSDictionary *dict, const char *key, uint32_t value)
{
	OSNumber *n = OSNumber::withNumber(value, 32);
	if (n != NULL) {
		dict->setObject(key, n);
		n->release();
	}
}

/* So the layers of OpenGL ES programs ask for their pictures. */
bool
IOCoreSurface::for_drawing(void)
{
	OSString *region = OSDynamicCast(OSString,
	    properties->getObject("IOSurfaceMemoryRegion"));

	return region != NULL && region->isEqualTo("PurpleGfxMem") &&
	    properties->getObject("IOSurfaceTileMode") != NULL;
}

/*
 * The picture of a program that holds the iPod sideways is turned by
 * CoreAnimation, in software: it reads down the columns. Going down one, each
 * row must have a cache line of its own until the next seven columns are read
 * too. The ARM1176's cache has 128 sets of four 32-byte lines, so rows of an
 * odd number of lines go through all sets. 480 pixels, 60 lines, would use 32
 * sets, and have nearly every pixel come from memory. (The other half of this
 * is large pages; see pmap.c.)
 */
void
IOCoreSurface::spread_rows(void)
{
	uint32_t row = bytes_per_row | 32;

	if (offset != 0 || (bytes_per_row & 31) != 0 || row > SURFACE_MAX_ROW ||
	    bytes_per_element == 0 || element_height != 1)
		return;
	bytes_per_row = row;
	if (alloc_size != 0 && alloc_size < height * row)
		alloc_size = height * row;
	put_number(properties, "IOSurfaceBytesPerRow", bytes_per_row);
	if (alloc_size != 0)
		put_number(properties, "IOSurfaceAllocSize", alloc_size);
}

bool
IOCoreSurface::read_geometry(void)
{
	OSArray *list = OSDynamicCast(OSArray,
	    properties->getObject("IOSurfacePlaneInfo"));
	uint32_t rows;

	width = number(properties, "IOSurfaceWidth", 0);
	height = number(properties, "IOSurfaceHeight", 0);
	format = number(properties, "IOSurfacePixelFormat", 0);
	/* iOS leaves this out for the formats it knows. */
	bytes_per_element = number(properties, "IOSurfaceBytesPerElement",
	    element_size(format));
	bytes_per_row = number(properties, "IOSurfaceBytesPerRow", 0);
	element_width = number(properties, "IOSurfaceElementWidth", 1);
	element_height = number(properties, "IOSurfaceElementHeight", 1);
	offset = number(properties, "IOSurfaceOffset", 0);
	alloc_size = number(properties, "IOSurfaceAllocSize", 0);

	if (width > SURFACE_MAX_SIDE || height > SURFACE_MAX_SIDE ||
	    bytes_per_row > SURFACE_MAX_ROW || bytes_per_element > 64 ||
	    element_width == 0 || element_width > 255 ||
	    element_height == 0 || element_height > 255)
		return false;
	if (list != NULL && !read_planes(list))
		return false;

	if (plane_count == 0) {
		uint32_t row = (width + element_width - 1) / element_width *
		    bytes_per_element;
		if (bytes_per_row == 0)
			bytes_per_row = (row + 63) & ~63u;
		if (bytes_per_row < row)
			return false;
		if (for_drawing())
			spread_rows();
		rows = (height + element_height - 1) / element_height;
		if (alloc_size == 0) {
			if (offset > SURFACE_MAX_BYTES)
				return false;
			alloc_size = offset + rows * bytes_per_row;
		}
		if (!fits(offset, rows, bytes_per_row, alloc_size))
			return false;
	} else {
		if (alloc_size == 0) {
			for (uint32_t i = 0; i < plane_count; i++) {
				uint64_t end = (uint64_t)planes[i].offset +
				    planes[i].size;
				if (end > SURFACE_MAX_BYTES)
					return false;
				if (end > alloc_size)
					alloc_size = (uint32_t)end;
			}
		}
		for (uint32_t i = 0; i < plane_count; i++) {
			if (!fits(planes[i].offset, planes[i].height,
			    planes[i].bytes_per_row, alloc_size))
				return false;
		}
	}
	return alloc_size != 0 && alloc_size <= SURFACE_MAX_BYTES;
}

bool
IOCoreSurface::allocate(task_t task, mach_vm_address_t address)
{
	uint32_t bytes = (1 + plane_count) * sizeof(SurfaceShared);

	if (task != NULL) {
		memory = IOMemoryDescriptor::withAddressRange(address, alloc_size,
		    kIODirectionInOut, task);
		if (memory == NULL || memory->prepare() != kIOReturnSuccess)
			return false;
		prepared = true;
	} else if (for_drawing() &&
	    (memory = v3d_surface_memory(alloc_size, &v3d_pixels)) != NULL) {
		/* zeroed there */
	} else {
		IOBufferMemoryDescriptor *b =
		    IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
		    kIODirectionInOut, round_page_32(alloc_size), page_size);
		if (b == NULL)
			return false;
		memory = b;
		bzero(b->getBytesNoCopy(), b->getCapacity());
	}
	/* A page of its own: processes see whole pages. */
	shared_memory = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
	    kIODirectionInOut, round_page_32(bytes), page_size);
	if (shared_memory == NULL)
		return false;
	shared = (SurfaceShared *)shared_memory->getBytesNoCopy();
	bzero(shared, shared_memory->getCapacity());
	return true;
}

IOCoreSurface *
IOCoreSurface::make(task_t task, mach_vm_address_t address, OSDictionary *dict)
{
	IOCoreSurface *s = new IOCoreSurface;

	if (s == NULL)
		return NULL;
	if (!s->init()) {
		s->release();
		return NULL;
	}
	dict->retain();
	s->properties = dict;
	if (!s->read_geometry() || !s->allocate(task, address)) {
		s->release();
		return NULL;
	}
	s->users = 1;

	lock_table();
	for (bool taken = true; taken; ) {
		if (++gLastID == 0)
			gLastID = 1;
		taken = false;
		for (IOCoreSurface *o = gSurfaces; o != NULL; o = o->next)
			taken |= o->id == gLastID;
	}
	s->id = gLastID;
	s->next = gSurfaces;
	gSurfaces = s;
	unlock_table();
	return s;
}

IOCoreSurface *
IOCoreSurface::create(OSDictionary *dict)
{
	return make(NULL, 0, dict);
}

IOCoreSurface *
IOCoreSurface::wrap(task_t task, mach_vm_address_t address, OSDictionary *dict)
{
	return make(task, address, dict);
}

IOCoreSurface *
IOCoreSurface::lookup(uint32_t surface_id)
{
	IOCoreSurface *s;

	lock_table();
	for (s = gSurfaces; s != NULL && s->id != surface_id; s = s->next)
		;
	if (s != NULL)
		s->users++;
	unlock_table();
	return s;
}

void
IOCoreSurface::drop(void)
{
	bool last;

	lock_table();
	last = --users == 0;
	if (last) {
		IOCoreSurface **p = &gSurfaces;
		while (*p != this)
			p = &(*p)->next;
		*p = next;
	}
	unlock_table();
	if (last)
		release();
}

uint8_t *
IOCoreSurface::pixels(void)
{
	IOBufferMemoryDescriptor *b =
	    OSDynamicCast(IOBufferMemoryDescriptor, memory);

	if (v3d_pixels != NULL)
		return v3d_pixels;
	if (b != NULL)
		return (uint8_t *)b->getBytesNoCopy();
	if (kernel_map == NULL) {
		IOMemoryMap *map = memory->map();
		if (map != NULL && !OSCompareAndSwapPtr(NULL, map, &kernel_map))
			map->release();
	}
	return kernel_map != NULL ?
	    (uint8_t *)(uintptr_t)kernel_map->getAddress() : NULL;
}

void
IOCoreSurface::free(void)
{
	if (kernel_map != NULL)
		kernel_map->release();
	if (memory != NULL) {
		if (prepared)
			memory->complete();
		memory->release();
	}
	if (shared_memory != NULL)
		shared_memory->release();
	if (planes != NULL)
		IODelete(planes, SurfacePlane, plane_count);
	if (properties != NULL)
		properties->release();
	super::free();
}

/* ---- What a process gets told about a surface ---- */

struct SurfacePlaneInfo {
	uint32_t	shared;			/* a SurfaceShared, mapped */
	uint32_t	width, height, base, offset, bytes_per_row, size;
	uint16_t	bytes_per_element;
	uint8_t		element_width, element_height;
	uint32_t	seed;
};

struct SurfaceInfo {
	uint32_t	address;		/* the memory, mapped */
	uint32_t	id, alloc_size, width, height, bytes_per_row, offset;
	uint32_t	format, map_size, plane_count, reserved;
	uint16_t	bytes_per_element;
	uint8_t		element_width, element_height;
	uint32_t	seed;
	uint32_t	shared;			/* a SurfaceShared, mapped */
	SurfacePlaneInfo plane[SURFACE_MAX_PLANES];
	uint8_t		tiled, pad[3];
};
typedef char surface_info_size_check[sizeof(SurfaceInfo) == 0x4bc ? 1 : -1];

struct SurfaceLimits {
	uint32_t	base_align_mask, row_align_mask;
	uint32_t	max_bytes_per_row, max_width, max_height;
};

struct SurfaceLockRequest {
	uint32_t	id, options, plane;
};
#define SURFACE_LOCK_READ_ONLY	1u

struct SurfaceImage {
	uint32_t	width, height, format, bytes_per_element;
	uint32_t	bytes_per_row, address, size;
};

/* ---- One process's connection ---- */

enum {
	kSurfaceCreate = 0, kSurfaceRelease, kSurfaceLock, kSurfaceUnlock,
	kSurfaceLockPlane, kSurfaceUnlockPlane, kSurfaceLookup,
	kSurfaceSetYCbCrMatrix, kSurfaceWrapImage, kSurfaceWrapMemory,
	kSurfaceGetYCbCrMatrix, kSurfaceSetValue, kSurfaceCopyValue,
	kSurfaceRemoveValue, kSurfaceBindAccel, kSurfaceBindAccelOnPlane,
	kSurfaceGetLimits, kSurfaceIncrementUse, kSurfaceDecrementUse,
	kSurfaceSetNotify = 20, kSurfaceRemoveNotify = 21,
};

struct SurfaceEntry {
	SurfaceEntry	*next;
	IOCoreSurface	*surface;
	IOMemoryMap	*map, *shared_map;
	uint32_t	refs;
	uint32_t	uses;
};

class IOCoreSurfaceRootUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IOCoreSurfaceRootUserClient)

public:
	virtual bool		initWithTask(task_t task, void *security_id,
				    UInt32 type);
	virtual IOReturn	clientClose(void);
	virtual void		free(void);
	virtual IOReturn	externalMethod(uint32_t selector,
				    IOExternalMethodArguments *args,
				    IOExternalMethodDispatch *dispatch,
				    OSObject *target, void *reference);

private:
	task_t			fTask;
	uint32_t		fSurfaceID;	/* a port made for one surface */
	IOLock			*fLock;
	SurfaceEntry		*fEntries;
	IOCoreSurfaceRootUserClient *fNext;

	SurfaceEntry		*find(uint32_t surface_id);
	IOReturn		adopt(IOCoreSurface *s, SurfaceInfo *info);
	void			discard(SurfaceEntry *e);
	void			describe(SurfaceEntry *e, SurfaceInfo *info);
	IOReturn		give(IOCoreSurface *s,
				    IOExternalMethodArguments *args);
	IOReturn		create(IOExternalMethodArguments *args);
	IOReturn		wrap(IOExternalMethodArguments *args,
				    uint32_t selector);
	IOReturn		lookup_by_port(IOExternalMethodArguments *args);
	IOReturn		lock_surface(IOExternalMethodArguments *args,
				    bool plane);
	IOReturn		unlock_surface(IOExternalMethodArguments *args,
				    bool plane);
	IOReturn		set_value(IOExternalMethodArguments *args);
	IOReturn		copy_value(IOExternalMethodArguments *args);
	IOReturn		remove_value(IOExternalMethodArguments *args);
	IOReturn		count_use(uint32_t surface_id, bool more);
	void			close_all(void);
};

OSDefineMetaClassAndStructors(IOCoreSurfaceRootUserClient, IOUserClient)
#undef super
#define super IOUserClient

/* The connections, to find the one of a process handed a surface's port. */
static IOCoreSurfaceRootUserClient *gClients;	/* under the table lock */

bool
IOCoreSurfaceRootUserClient::initWithTask(task_t task, void *security_id,
    UInt32 type)
{
	if (!super::initWithTask(task, security_id, type))
		return false;
	fTask = task;
	fSurfaceID = type;
	fLock = IOLockAlloc();
	if (fLock == NULL)
		return false;
	if (type == 0) {
		IOCoreSurface::lock_table();
		fNext = gClients;
		gClients = this;
		IOCoreSurface::unlock_table();
	}
	return true;
}

SurfaceEntry *
IOCoreSurfaceRootUserClient::find(uint32_t surface_id)
{
	SurfaceEntry *e = fEntries;

	while (e != NULL && e->surface->id != surface_id)
		e = e->next;
	return e;
}

void
IOCoreSurfaceRootUserClient::discard(SurfaceEntry *e)
{
	if (e->uses != 0)
		OSAddAtomic(-1, (volatile SInt32 *)&e->surface->shared->use_count);
	if (e->map != NULL)
		e->map->release();
	if (e->shared_map != NULL)
		e->shared_map->release();
	e->surface->drop();
	IODelete(e, SurfaceEntry, 1);
}

void
IOCoreSurfaceRootUserClient::describe(SurfaceEntry *e, SurfaceInfo *info)
{
	IOCoreSurface *s = e->surface;
	uint32_t shared = (uint32_t)e->shared_map->getAddress();

	bzero(info, sizeof(*info));
	info->address = (uint32_t)e->map->getAddress();
	info->id = s->id;
	info->alloc_size = s->alloc_size;
	info->width = s->width;
	info->height = s->height;
	info->bytes_per_row = s->bytes_per_row;
	info->offset = s->offset;
	info->format = s->format;
	info->map_size = s->alloc_size;
	info->plane_count = s->plane_count;
	info->bytes_per_element = (uint16_t)s->bytes_per_element;
	info->element_width = (uint8_t)s->element_width;
	info->element_height = (uint8_t)s->element_height;
	info->seed = s->shared[0].seed;
	info->shared = shared;
	for (uint32_t i = 0; i < s->plane_count; i++) {
		SurfacePlane *p = &s->planes[i];
		SurfacePlaneInfo *o = &info->plane[i];
		o->shared = shared + (1 + i) * sizeof(SurfaceShared);
		o->width = p->width;
		o->height = p->height;
		o->base = p->base;
		o->offset = p->offset;
		o->bytes_per_row = p->bytes_per_row;
		o->size = p->size;
		o->bytes_per_element = (uint16_t)p->bytes_per_element;
		o->element_width = (uint8_t)p->element_width;
		o->element_height = (uint8_t)p->element_height;
		o->seed = s->shared[1 + i].seed;
	}
}

/* Takes over the caller's use of s, whatever happens. */
IOReturn
IOCoreSurfaceRootUserClient::adopt(IOCoreSurface *s, SurfaceInfo *info)
{
	SurfaceEntry *e;

	IOLockLock(fLock);
	e = find(s->id);
	if (e != NULL) {
		e->refs++;
		describe(e, info);
		IOLockUnlock(fLock);
		s->drop();
		return kIOReturnSuccess;
	}
	e = IONew(SurfaceEntry, 1);
	if (e == NULL) {
		IOLockUnlock(fLock);
		s->drop();
		return kIOReturnNoMemory;
	}
	bzero(e, sizeof(*e));
	e->surface = s;
	e->refs = 1;
	e->map = s->memory->createMappingInTask(fTask, 0, kIOMapAnywhere);
	e->shared_map = s->shared_memory->createMappingInTask(fTask, 0,
	    kIOMapAnywhere | kIOMapReadOnly);
	if (e->map == NULL || e->shared_map == NULL) {
		IOLockUnlock(fLock);
		discard(e);
		return kIOReturnVMError;
	}
	e->next = fEntries;
	fEntries = e;
	describe(e, info);
	IOLockUnlock(fLock);
	return kIOReturnSuccess;
}

IOReturn
IOCoreSurfaceRootUserClient::give(IOCoreSurface *s,
    IOExternalMethodArguments *args)
{
	if (args->structureOutput == NULL ||
	    args->structureOutputSize < sizeof(SurfaceInfo)) {
		s->drop();
		return kIOReturnBadArgument;
	}
	args->structureOutputSize = sizeof(SurfaceInfo);
	return adopt(s, (SurfaceInfo *)args->structureOutput);
}

/*
 * The structure a call came with, as a string that is safely terminated.
 * Big ones arrive as memory of the caller.
 */
static char *
copy_input(IOExternalMethodArguments *args, uint32_t *size)
{
	IOMemoryDescriptor *md = args->structureInputDescriptor;
	uint32_t n = md != NULL ? (uint32_t)md->getLength() :
	    args->structureInputSize;
	char *text;

	if (n == 0 || n > SURFACE_XML_MAX)
		return NULL;
	text = (char *)IOMalloc(n + 1);
	if (text == NULL)
		return NULL;
	if (md == NULL) {
		bcopy(args->structureInput, text, n);
	} else {
		bool ok = md->prepare() == kIOReturnSuccess;
		if (ok) {
			ok = md->readBytes(0, text, n) == n;
			md->complete();
		}
		if (!ok) {
			IOFree(text, n + 1);
			return NULL;
		}
	}
	text[n] = 0;
	*size = n;
	return text;
}

IOReturn
IOCoreSurfaceRootUserClient::create(IOExternalMethodArguments *args)
{
	uint32_t size;
	char *text = copy_input(args, &size);
	OSObject *object;
	OSDictionary *dict;
	IOCoreSurface *s;

	if (text == NULL)
		return kIOReturnBadArgument;
	object = OSUnserializeXML(text);
	IOFree(text, size + 1);
	dict = OSDynamicCast(OSDictionary, object);
	s = dict != NULL ? IOCoreSurface::create(dict) : NULL;
	if (object != NULL)
		object->release();
	return s != NULL ? give(s, args) : kIOReturnBadArgument;
}

/* A surface over memory the process already has. */
IOReturn
IOCoreSurfaceRootUserClient::wrap(IOExternalMethodArguments *args,
    uint32_t selector)
{
	OSDictionary *dict;
	mach_vm_address_t address;
	IOCoreSurface *s;

	if (args->structureInput == NULL)
		return kIOReturnBadArgument;
	dict = OSDictionary::withCapacity(8);
	if (dict == NULL)
		return kIOReturnNoMemory;
	if (selector == kSurfaceWrapMemory) {
		uint64_t in[2];
		if (args->structureInputSize < sizeof(in)) {
			dict->release();
			return kIOReturnBadArgument;
		}
		bcopy(args->structureInput, in, sizeof(in));
		if (in[1] > SURFACE_MAX_BYTES) {
			dict->release();
			return kIOReturnBadArgument;
		}
		address = in[0];
		put_number(dict, "IOSurfaceAllocSize", (uint32_t)in[1]);
	} else {
		SurfaceImage in;
		if (args->structureInputSize < sizeof(in)) {
			dict->release();
			return kIOReturnBadArgument;
		}
		bcopy(args->structureInput, &in, sizeof(in));
		address = in.address;
		put_number(dict, "IOSurfaceWidth", in.width);
		put_number(dict, "IOSurfaceHeight", in.height);
		put_number(dict, "IOSurfacePixelFormat", in.format);
		put_number(dict, "IOSurfaceBytesPerElement", in.bytes_per_element);
		put_number(dict, "IOSurfaceBytesPerRow", in.bytes_per_row);
	}
	s = IOCoreSurface::wrap(fTask, address, dict);
	dict->release();
	return s != NULL ? give(s, args) : kIOReturnBadArgument;
}

/*
 * This connection stands for one surface, and its port was sent to another
 * process, which asks for the surface with it. The surface goes on that
 * process's own connection, where it will also give it back.
 */
IOReturn
IOCoreSurfaceRootUserClient::lookup_by_port(IOExternalMethodArguments *args)
{
	IOCoreSurfaceRootUserClient *client;
	IOCoreSurface *s;
	IOReturn err;

	IOCoreSurface::lock_table();
	for (client = gClients; client != NULL; client = client->fNext) {
		if (client->fTask == current_task()) {
			client->retain();
			break;
		}
	}
	IOCoreSurface::unlock_table();
	if (client == NULL)
		return kIOReturnNotOpen;
	s = IOCoreSurface::lookup(fSurfaceID);
	err = s != NULL ? client->give(s, args) : kIOReturnNotFound;
	client->release();
	return err;
}

IOReturn
IOCoreSurfaceRootUserClient::lock_surface(IOExternalMethodArguments *args,
    bool plane)
{
	const SurfaceLockRequest *in =
	    (const SurfaceLockRequest *)args->structureInput;
	SurfaceEntry *e;

	if (in == NULL || args->structureInputSize < sizeof(*in) ||
	    args->structureOutput == NULL ||
	    args->structureOutputSize < sizeof(SurfaceInfo))
		return kIOReturnBadArgument;
	IOLockLock(fLock);
	e = find(in->id);
	if (e != NULL && (!plane || in->plane < e->surface->plane_count)) {
		describe(e, (SurfaceInfo *)args->structureOutput);
		args->structureOutputSize = sizeof(SurfaceInfo);
	} else {
		e = NULL;
	}
	IOLockUnlock(fLock);
	return e != NULL ? kIOReturnSuccess : kIOReturnNotFound;
}

/* Someone may have drawn: the seed tells the others. */
IOReturn
IOCoreSurfaceRootUserClient::unlock_surface(IOExternalMethodArguments *args,
    bool plane)
{
	const SurfaceLockRequest *in =
	    (const SurfaceLockRequest *)args->structureInput;
	SurfaceEntry *e;

	if (in == NULL || args->structureInputSize < sizeof(*in) ||
	    args->structureOutput == NULL || args->structureOutputSize < 4)
		return kIOReturnBadArgument;
	IOLockLock(fLock);
	e = find(in->id);
	if (e != NULL && (!plane || in->plane < e->surface->plane_count)) {
		SurfaceShared *shared = e->surface->shared;
		if (!(in->options & SURFACE_LOCK_READ_ONLY)) {
			OSIncrementAtomic((volatile SInt32 *)&shared->seed);
			if (plane)
				OSIncrementAtomic((volatile SInt32 *)
				    &shared[1 + in->plane].seed);
		}
		*(uint32_t *)args->structureOutput =
		    plane ? shared[1 + in->plane].seed : shared->seed;
		args->structureOutputSize = 4;
	} else {
		e = NULL;
	}
	IOLockUnlock(fLock);
	return e != NULL ? kIOReturnSuccess : kIOReturnNotFound;
}

/* In: the surface, then an XML array of a value and its name. */
IOReturn
IOCoreSurfaceRootUserClient::set_value(IOExternalMethodArguments *args)
{
	uint32_t size;
	char *text = copy_input(args, &size);
	OSObject *object = NULL, *value = NULL;
	OSArray *pair;
	OSString *key;
	SurfaceEntry *e;
	IOReturn err = kIOReturnBadArgument;

	if (text == NULL)
		return kIOReturnBadArgument;
	if (size > 4)
		object = OSUnserializeXML(text + 4);
	pair = OSDynamicCast(OSArray, object);
	if (pair != NULL)
		value = pair->getObject(0);
	if (value != NULL) {
		key = OSDynamicCast(OSString, pair->getObject(1));
		IOLockLock(fLock);
		e = find(*(uint32_t *)text);
		err = kIOReturnNotFound;
		if (e != NULL) {
			OSDictionary *all = OSDynamicCast(OSDictionary, value);
			err = kIOReturnSuccess;
			IOCoreSurface::lock_table();
			if (key != NULL)
				e->surface->properties->setObject(key, value);
			else if (all != NULL)
				e->surface->properties->merge(all);
			else
				err = kIOReturnBadArgument;
			IOCoreSurface::unlock_table();
		}
		IOLockUnlock(fLock);
	}
	if (object != NULL)
		object->release();
	IOFree(text, size + 1);
	return err;
}

/* In: the surface, then a name, or an empty one for everything. Out: XML. */
IOReturn
IOCoreSurfaceRootUserClient::copy_value(IOExternalMethodArguments *args)
{
	const char *in = (const char *)args->structureInput;
	IOMemoryDescriptor *md = args->structureOutputDescriptor;
	uint32_t room = md != NULL ? (uint32_t)md->getLength() :
	    args->structureOutputSize;
	OSSerialize *text;
	SurfaceEntry *e;
	uint32_t length = 0;
	IOReturn err = kIOReturnNotFound;

	if (in == NULL || args->structureInputSize < 5 ||
	    in[args->structureInputSize - 1] != 0)
		return kIOReturnBadArgument;
	text = OSSerialize::withCapacity(4096);
	if (text == NULL)
		return kIOReturnNoMemory;
	IOLockLock(fLock);
	e = find(*(const uint32_t *)in);
	if (e != NULL) {
		OSObject *value;
		IOCoreSurface::lock_table();
		value = in[4] == 0 ? e->surface->properties :
		    e->surface->properties->getObject(in + 4);
		if (value != NULL)
			err = value->serialize(text) ? kIOReturnSuccess :
			    kIOReturnNoMemory;
		IOCoreSurface::unlock_table();
	}
	IOLockUnlock(fLock);

	if (err == kIOReturnSuccess) {
		length = text->getLength();
		if (length > room) {
			err = kIOReturnNoSpace;
		} else if (md == NULL) {
			bcopy(text->text(), args->structureOutput, length);
			args->structureOutputSize = length;
		} else if (md->prepare() == kIOReturnSuccess) {
			if (md->writeBytes(0, text->text(), length) != length)
				err = kIOReturnVMError;
			md->complete();
			args->structureOutputDescriptorSize = length;
		} else {
			err = kIOReturnVMError;
		}
	}
	text->release();
	return err;
}

IOReturn
IOCoreSurfaceRootUserClient::remove_value(IOExternalMethodArguments *args)
{
	const char *in = (const char *)args->structureInput;
	SurfaceEntry *e;

	if (in == NULL || args->structureInputSize < 5 ||
	    in[args->structureInputSize - 1] != 0)
		return kIOReturnBadArgument;
	IOLockLock(fLock);
	e = find(*(const uint32_t *)in);
	if (e != NULL) {
		IOCoreSurface::lock_table();
		if (in[4] == 0)
			e->surface->properties->flushCollection();
		else
			e->surface->properties->removeObject(in + 4);
		IOCoreSurface::unlock_table();
	}
	IOLockUnlock(fLock);
	return e != NULL ? kIOReturnSuccess : kIOReturnNotFound;
}

/* A process counts its own uses; the surface counts processes using it. */
IOReturn
IOCoreSurfaceRootUserClient::count_use(uint32_t surface_id, bool more)
{
	SurfaceEntry *e;
	IOReturn err = kIOReturnSuccess;

	IOLockLock(fLock);
	e = find(surface_id);
	if (e == NULL) {
		err = kIOReturnNotFound;
	} else {
		volatile SInt32 *count =
		    (volatile SInt32 *)&e->surface->shared->use_count;
		if (more && e->uses++ == 0)
			OSIncrementAtomic(count);
		else if (!more && e->uses != 0 && --e->uses == 0)
			OSDecrementAtomic(count);
	}
	IOLockUnlock(fLock);
	return err;
}

IOReturn
IOCoreSurfaceRootUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch,
    OSObject *target, void *reference)
{
	uint32_t in0 = args->scalarInputCount > 0 ?
	    (uint32_t)args->scalarInput[0] : 0;
	SurfaceEntry *e, **p;
	IOCoreSurface *s;

	(void)dispatch;
	(void)target;
	(void)reference;

	if (fSurfaceID != 0)
		return selector == 0 ? lookup_by_port(args) :
		    kIOReturnUnsupported;

	switch (selector) {
	case kSurfaceCreate:
		return create(args);
	case kSurfaceLookup:
		s = IOCoreSurface::lookup(in0);
		return s != NULL ? give(s, args) : kIOReturnNotFound;
	case kSurfaceRelease:
		IOLockLock(fLock);
		for (p = &fEntries; (e = *p) != NULL; p = &e->next) {
			if (e->surface->id == in0)
				break;
		}
		if (e != NULL && --e->refs == 0)
			*p = e->next;
		else
			e = NULL;
		IOLockUnlock(fLock);
		if (e != NULL)
			discard(e);
		return kIOReturnSuccess;
	case kSurfaceLock:
	case kSurfaceLockPlane:
		return lock_surface(args, selector == kSurfaceLockPlane);
	case kSurfaceUnlock:
	case kSurfaceUnlockPlane:
		return unlock_surface(args, selector == kSurfaceUnlockPlane);
	case kSurfaceWrapImage:
	case kSurfaceWrapMemory:
		return wrap(args, selector);
	case kSurfaceSetYCbCrMatrix:
		if (args->scalarInputCount < 2)
			return kIOReturnBadArgument;
		IOLockLock(fLock);
		if ((e = find(in0)) != NULL)
			e->surface->color_matrix = (uint32_t)args->scalarInput[1];
		IOLockUnlock(fLock);
		return e != NULL ? kIOReturnSuccess : kIOReturnNotFound;
	case kSurfaceGetYCbCrMatrix:
		if (args->scalarOutputCount < 1)
			return kIOReturnBadArgument;
		IOLockLock(fLock);
		if ((e = find(in0)) != NULL)
			args->scalarOutput[0] = e->surface->color_matrix;
		IOLockUnlock(fLock);
		return e != NULL ? kIOReturnSuccess : kIOReturnNotFound;
	case kSurfaceSetValue:
		return set_value(args);
	case kSurfaceCopyValue:
		return copy_value(args);
	case kSurfaceRemoveValue:
		return remove_value(args);
	case kSurfaceIncrementUse:
	case kSurfaceDecrementUse:
		return count_use(in0, selector == kSurfaceIncrementUse);
	case kSurfaceGetLimits: {
		SurfaceLimits *limits = (SurfaceLimits *)args->structureOutput;
		if (limits == NULL || args->structureOutputSize < sizeof(*limits))
			return kIOReturnBadArgument;
		limits->base_align_mask = 63;
		limits->row_align_mask = 63;
		limits->max_bytes_per_row = SURFACE_MAX_ROW;
		limits->max_width = SURFACE_MAX_SIDE;
		limits->max_height = SURFACE_MAX_SIDE;
		args->structureOutputSize = sizeof(*limits);
		return kIOReturnSuccess;
	}
	default:
		/* Graphics chip handles, and notices of a surface's end. */
		return kIOReturnUnsupported;
	}
}

void
IOCoreSurfaceRootUserClient::close_all(void)
{
	IOCoreSurfaceRootUserClient **p;
	SurfaceEntry *e;

	IOCoreSurface::lock_table();
	for (p = &gClients; *p != NULL && *p != this; p = &(*p)->fNext)
		;
	if (*p == this)
		*p = fNext;
	IOCoreSurface::unlock_table();

	IOLockLock(fLock);
	e = fEntries;
	fEntries = NULL;
	IOLockUnlock(fLock);
	while (e != NULL) {
		SurfaceEntry *next = e->next;
		discard(e);
		e = next;
	}
}

IOReturn
IOCoreSurfaceRootUserClient::clientClose(void)
{
	close_all();
	terminate();
	return kIOReturnSuccess;
}

void
IOCoreSurfaceRootUserClient::free(void)
{
	if (fLock != NULL) {
		close_all();
		IOLockFree(fLock);
	}
	super::free();
}

/* ---- The service ---- */

OSDefineMetaClassAndStructors(IOCoreSurfaceRoot, IOService)
#undef super
#define super IOService

bool
IOCoreSurfaceRoot::start(IOService *provider)
{
	if (!super::start(provider))
		return false;
	setName("IOCoreSurfaceRoot");
	registerService();
	return true;
}

/* The type is 0, or a surface to make a port for. */
IOReturn
IOCoreSurfaceRoot::newUserClient(task_t task, void *security_id, UInt32 type,
    IOUserClient **handler)
{
	IOCoreSurfaceRootUserClient *client;
	if (type != 0) {
		IOCoreSurface *s = IOCoreSurface::lookup(type);
		if (s == NULL)
			return kIOReturnNotFound;
		s->drop();
	}
	client = new IOCoreSurfaceRootUserClient;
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
