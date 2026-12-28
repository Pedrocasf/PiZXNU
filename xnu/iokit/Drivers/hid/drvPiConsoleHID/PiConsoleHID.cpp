/*
 * PiZXNU: touches, buttons and keys for iOS, sent by a PC over the console.
 *
 * iOS reads its input devices through services with the property
 * HIDServiceSupport. A plug-in of Apple's IOHIDFamily opens each of them, maps
 * a queue, and turns every entry into an event: a header, then the event and
 * its children. The layouts are those iOS 4.2.1 reads; IOHIDFamily's published
 * sources describe a slightly later version.
 *
 * Two such services are made here, a touch panel and a set of buttons, and a
 * third, a keyboard, when the PC sends its first key: iOS hides the keyboard on
 * the screen while there is a real one. The PC
 * also sends the time, as the board has no clock of its own.
 * pexpert's console code picks the commands out of what the PC types
 * (pexpert/arm/pe_serial.c); a real touch panel would only have to call
 * touch() instead.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IODataQueue.h>
#include <kern/thread_call.h>
#include <kern/clock.h>
#include <pexpert/arm/console_input.h>
#include "../../graphics/drvBCM2835Display/BCM2835Display.h"

#define QUEUE_BYTES		8192
#define EVENTS_WAITING		256u	/* a power of 2 */

/* HID usage pages and usages. */
#define PAGE_DESKTOP		0x01u
#define USAGE_KEYBOARD		0x06u
#define PAGE_KEYBOARD		0x07u
#define PAGE_CONSUMER		0x0cu
#define USAGE_CONSUMER_CONTROL	0x01u
#define PAGE_DIGITIZER		0x0du
#define USAGE_MULTITOUCH	0x0cu	/* what iOS looks for */

/* A queue entry: this, then the events. */
struct HIDEntry {
	uint64_t	time;
	uint64_t	device;
	uint32_t	options;
	uint32_t	count;
};

struct HIDEvent {
	uint32_t	size;
	uint32_t	type;
	uint64_t	time;
	uint32_t	options;
};
#define EVENT_KEYBOARD		3u
#define EVENT_DIGITIZER		11u
#define OPTION_ABSOLUTE		0x00000001u
#define OPTION_RANGE		0x00010000u
#define OPTION_TOUCH		0x00020000u

struct KeyFields {
	uint16_t	page;
	uint16_t	usage;
	uint32_t	down;
};

/* Fractions are 16.16 fixed point. */
struct TouchFields {
	uint32_t	x, y, z;		/* 0 to 1 across the screen */
	uint32_t	index;
	uint32_t	kind;
	uint32_t	identity;
	uint32_t	changed;
	uint32_t	child_changed;
	uint32_t	buttons;
	uint32_t	pressure, barrel_pressure, twist;
	uint32_t	orientation_kind;
	uint32_t	quality, density, irregularity;
	uint32_t	major_radius, minor_radius;
};
#define KIND_FINGER		0x22u
#define KIND_HAND		0x23u
#define CHANGED_RANGE		0x1u
#define CHANGED_TOUCH		0x2u
#define CHANGED_POSITION	0x4u
#define FIXED(n)		((uint32_t)(n) << 16)

#define EVENT_HEADER_BYTES	20u
#define KEY_BYTES		(EVENT_HEADER_BYTES + sizeof(KeyFields))
#define TOUCH_BYTES		(EVENT_HEADER_BYTES + sizeof(TouchFields))
#define ENTRY_BYTES_MAX		(sizeof(HIDEntry) + 2 * TOUCH_BYTES)

/*
 * One input device, for any number of clients. The plug-in only takes a
 * service of a class with this name.
 */
class IOHIDEventService : public IOService {
	OSDeclareDefaultStructors(IOHIDEventService)

public:
	static IOHIDEventService *make(IOService *parent, const char *product,
				    uint32_t page, uint32_t usage);
	virtual void		free(void);
	virtual IOReturn	newUserClient(task_t task, void *security_id,
				    UInt32 type, OSDictionary *properties,
				    IOUserClient **handler);
	virtual IOReturn	setProperties(OSObject *properties);

	void			attach_queue(class PiHIDUserClient *client);
	void			detach_queue(class PiHIDUserClient *client);
	bool			in_use(void);
	void			key(uint32_t page, uint32_t usage, bool down);
	void			touch(uint32_t x, uint32_t y, bool down,
				    uint32_t changed);

private:
	IOLock			*fLock;
	const char		*fProduct;
	class PiHIDUserClient	*fClients;

	void			send(uint8_t *entry, uint32_t events,
				    uint32_t bytes, uint64_t time);
};

/* What the plug-in in the process opens. */
class PiHIDUserClient : public IOUserClient {
	OSDeclareDefaultStructors(PiHIDUserClient)

public:
	virtual bool		initWithTask(task_t task, void *security_id,
				    UInt32 type);
	virtual bool		start(IOService *provider);
	virtual void		stop(IOService *provider);
	virtual void		free(void);
	virtual IOReturn	clientClose(void);
	virtual IOReturn	registerNotificationPort(mach_port_t port,
				    UInt32 type, io_user_reference_t reference);
	virtual IOReturn	clientMemoryForType(UInt32 type,
				    IOOptionBits *options,
				    IOMemoryDescriptor **memory);
	virtual IOReturn	setProperties(OSObject *properties);
	virtual IOReturn	externalMethod(uint32_t selector,
				    IOExternalMethodArguments *args,
				    IOExternalMethodDispatch *dispatch,
				    OSObject *target, void *reference);

	bool			listening(void) { return fPort != MACH_PORT_NULL; }

	PiHIDUserClient		*next;		/* under the service's lock */
	IODataQueue		*queue;

private:
	IOHIDEventService		*fService;
	mach_port_t		fPort;
};

/* Takes the commands from the console and hands them to the devices. */
class PiConsoleHID : public IOService {
	OSDeclareDefaultStructors(PiConsoleHID)

public:
	virtual bool		start(IOService *provider);

private:
	IOHIDEventService		*fTouch, *fButtons, *fKeyboard;
	IOLock			*fLock;		/* one deliver() at a time */
	thread_call_t		fCall;
	pe_arm_input_t		fWaiting[EVENTS_WAITING];
	volatile uint32_t	fHead, fTail;	/* free-running */
	bool			fDown;

	static void		received(void *self, const pe_arm_input_t *in);
	static void		deliver(thread_call_param_t self,
				    thread_call_param_t);
	void			handle(const pe_arm_input_t *in);
	void			keyboard(uint32_t usage, bool down);
};

OSDefineMetaClassAndStructors(IOHIDEventService, IOService)
#undef super
#define super IOService

static void
set_number(OSDictionary *d, const char *key, uint32_t value)
{
	OSNumber *n = OSNumber::withNumber(value, 32);

	if (n != NULL) {
		d->setObject(key, n);
		n->release();
	}
}

static void
set_string(OSDictionary *d, const char *key, const char *value)
{
	OSString *s = OSString::withCString(value);

	if (s != NULL) {
		d->setObject(key, s);
		s->release();
	}
}

IOHIDEventService *
IOHIDEventService::make(IOService *parent, const char *product, uint32_t page,
    uint32_t usage)
{
	IOHIDEventService *me = new IOHIDEventService;
	OSDictionary *d = OSDictionary::withCapacity(12);
	OSDictionary *pair = OSDictionary::withCapacity(2);
	OSDictionary *plugins = OSDictionary::withCapacity(2);
	OSArray *pairs = OSArray::withCapacity(1);
	const char *plugin = "IOHIDFamily.kext/PlugIns/IOHIDLib.plugin";
	bool ok = false;

	if (me != NULL && d != NULL && pair != NULL && plugins != NULL &&
	    pairs != NULL) {
		d->setObject("HIDServiceSupport", kOSBooleanTrue);
		set_string(d, "Transport", "Console");
		set_string(d, "Manufacturer", "PiZXNU");
		set_string(d, "Product", product);
		set_number(d, "PrimaryUsagePage", page);
		set_number(d, "PrimaryUsage", usage);
		set_number(pair, "DeviceUsagePage", page);
		set_number(pair, "DeviceUsage", usage);
		pairs->setObject(pair);
		d->setObject("DeviceUsagePairs", pairs);
		/* The two plug-in types that a HID event service has. */
		set_string(plugins, "0516B563-B15B-11DA-96EB-0014519758EF",
		    plugin);
		set_string(plugins, "7DDEECA8-A7B4-11DA-8A0E-0014519758EF",
		    plugin);
		d->setObject("IOCFPlugInTypes", plugins);
		ok = me->init(d);
	}
	if (d != NULL)
		d->release();
	if (pair != NULL)
		pair->release();
	if (plugins != NULL)
		plugins->release();
	if (pairs != NULL)
		pairs->release();
	if (ok) {
		me->fProduct = product;
		ok = (me->fLock = IOLockAlloc()) != NULL;
	}
	if (ok && me->attach(parent)) {
		if (me->start(parent)) {
			me->registerService();
			return me;
		}
		me->detach(parent);
	}
	if (me != NULL)
		me->release();
	return NULL;
}

void
IOHIDEventService::free(void)
{
	if (fLock != NULL)
		IOLockFree(fLock);
	super::free();
}

IOReturn
IOHIDEventService::newUserClient(task_t task, void *security_id, UInt32 type,
    OSDictionary *properties, IOUserClient **handler)
{
	PiHIDUserClient *client = new PiHIDUserClient;

	(void)properties;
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
	IOLog("PiConsoleHID: %s in use\n", fProduct);
	*handler = client;
	return kIOReturnSuccess;
}

/*
 * Settings of a real touch panel (scan rate, power); none apply here. But iOS
 * also says how the app in front is turned.
 */
IOReturn
IOHIDEventService::setProperties(OSObject *properties)
{
	OSDictionary *d = OSDynamicCast(OSDictionary, properties);
	OSNumber *turned = d == NULL ? NULL :
	    OSDynamicCast(OSNumber, d->getObject("GraphicsOrientation"));

	if (turned != NULL)
		bcm2835_display_app_turned(turned->unsigned32BitValue());
	return kIOReturnSuccess;
}

void
IOHIDEventService::attach_queue(PiHIDUserClient *client)
{
	IOLockLock(fLock);
	client->next = fClients;
	fClients = client;
	IOLockUnlock(fLock);
}

void
IOHIDEventService::detach_queue(PiHIDUserClient *client)
{
	PiHIDUserClient **p;

	IOLockLock(fLock);
	for (p = &fClients; *p != NULL; p = &(*p)->next) {
		if (*p == client) {
			*p = client->next;
			break;
		}
	}
	IOLockUnlock(fLock);
}

/* Whether someone waits for events. */
bool
IOHIDEventService::in_use(void)
{
	PiHIDUserClient *client;
	bool found = false;

	IOLockLock(fLock);
	for (client = fClients; client != NULL; client = client->next)
		found = found || client->listening();
	IOLockUnlock(fLock);
	return found;
}

/* Fills in the entry's header and gives a copy to every client. */
void
IOHIDEventService::send(uint8_t *entry, uint32_t events, uint32_t bytes,
    uint64_t time)
{
	HIDEntry header;
	PiHIDUserClient *client;

	header.time = time;
	header.device = getRegistryEntryID();
	header.options = 0;
	header.count = events;
	bcopy(&header, entry, sizeof(header));
	IOLockLock(fLock);
	for (client = fClients; client != NULL; client = client->next)
		(void)client->queue->enqueue(entry, bytes);
	IOLockUnlock(fLock);
}

static void
put_event(uint8_t *at, uint32_t type, uint32_t options, uint64_t time,
    const void *fields, uint32_t bytes)
{
	HIDEvent e;

	e.size = EVENT_HEADER_BYTES + bytes;
	e.type = type;
	e.time = time;
	e.options = options;
	bcopy(&e, at, EVENT_HEADER_BYTES);
	bcopy(fields, at + EVENT_HEADER_BYTES, bytes);
}

void
IOHIDEventService::key(uint32_t page, uint32_t usage, bool down)
{
	uint8_t entry[sizeof(HIDEntry) + KEY_BYTES];
	uint64_t time = mach_absolute_time();
	KeyFields k;

	k.page = (uint16_t)page;
	k.usage = (uint16_t)usage;
	k.down = down;
	put_event(entry + sizeof(HIDEntry), EVENT_KEYBOARD, OPTION_ABSOLUTE,
	    time, &k, sizeof(k));
	send(entry, 1, sizeof(entry), time);
}

/* A hand with one finger. */
void
IOHIDEventService::touch(uint32_t x, uint32_t y, bool down, uint32_t changed)
{
	uint8_t entry[ENTRY_BYTES_MAX];
	uint64_t time = mach_absolute_time();
	uint32_t options = OPTION_ABSOLUTE;
	TouchFields t;

	if (down)
		options |= OPTION_RANGE | OPTION_TOUCH;
	bzero(&t, sizeof(t));
	t.x = x;
	t.y = y;
	t.kind = KIND_HAND;
	t.changed = changed;
	t.child_changed = changed;
	put_event(entry + sizeof(HIDEntry), EVENT_DIGITIZER, options, time,
	    &t, sizeof(t));

	t.kind = KIND_FINGER;
	t.index = 1;
	t.identity = 2;			/* an index finger; 6 and up is ignored */
	t.child_changed = 0;
	t.pressure = down ? FIXED(1) : 0;
	t.orientation_kind = 2;		/* the fields from quality on count */
	t.quality = t.density = FIXED(1);
	t.major_radius = t.minor_radius = FIXED(5);
	put_event(entry + sizeof(HIDEntry) + TOUCH_BYTES, EVENT_DIGITIZER,
	    options, time, &t, sizeof(t));
	send(entry, 2, sizeof(entry), time);
}

OSDefineMetaClassAndStructors(PiHIDUserClient, IOUserClient)
#undef super
#define super IOUserClient

bool
PiHIDUserClient::initWithTask(task_t task, void *security_id, UInt32 type)
{
	if (!super::initWithTask(task, security_id, type))
		return false;
	queue = IODataQueue::withCapacity(QUEUE_BYTES);
	return queue != NULL;
}

bool
PiHIDUserClient::start(IOService *provider)
{
	if (!super::start(provider))
		return false;
	fService = OSDynamicCast(IOHIDEventService, provider);
	if (fService == NULL)
		return false;
	fService->attach_queue(this);
	return true;
}

void
PiHIDUserClient::stop(IOService *provider)
{
	if (fService != NULL)
		fService->detach_queue(this);
	super::stop(provider);
}

void
PiHIDUserClient::free(void)
{
	if (queue != NULL)
		queue->release();
	if (fPort != MACH_PORT_NULL)
		releaseNotificationPort(fPort);
	super::free();
}

IOReturn
PiHIDUserClient::clientClose(void)
{
	terminate();
	return kIOReturnSuccess;
}

IOReturn
PiHIDUserClient::registerNotificationPort(mach_port_t port, UInt32 type,
    io_user_reference_t reference)
{
	mach_port_t old;

	(void)type;
	(void)reference;
	/* Off the list, so that nothing is sent meanwhile. */
	fService->detach_queue(this);
	old = fPort;
	fPort = port;
	queue->setNotificationPort(port);
	fService->attach_queue(this);
	if (old != MACH_PORT_NULL)
		releaseNotificationPort(old);
	return kIOReturnSuccess;
}

IOReturn
PiHIDUserClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
    IOMemoryDescriptor **memory)
{
	if (type != 0)
		return kIOReturnBadArgument;
	*options = 0;
	*memory = queue->getMemoryDescriptor();
	return *memory != NULL ? kIOReturnSuccess : kIOReturnNoMemory;
}

IOReturn
PiHIDUserClient::setProperties(OSObject *properties)
{
	return fService->setProperties(properties);
}

IOReturn
PiHIDUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch,
    OSObject *target, void *reference)
{
	(void)args;
	(void)dispatch;
	(void)target;
	(void)reference;
	switch (selector) {
	case 0:				/* open */
	case 1:				/* close */
	case 3:				/* set an element, such as a light */
		return kIOReturnSuccess;
	case 2:				/* the state of a switch: we have none */
		return kIOReturnUnsupported;
	default:
		return kIOReturnBadArgument;
	}
}

OSDefineMetaClassAndStructors(PiConsoleHID, IOService)
#undef super
#define super IOService

bool
PiConsoleHID::start(IOService *provider)
{
	if (!super::start(provider))
		return false;
	fLock = IOLockAlloc();
	fCall = thread_call_allocate(deliver, this);
	fTouch = IOHIDEventService::make(this, "Touch panel", PAGE_DIGITIZER,
	    USAGE_MULTITOUCH);
	fButtons = IOHIDEventService::make(this, "Buttons", PAGE_CONSUMER,
	    USAGE_CONSUMER_CONTROL);
	if (fLock == NULL || fCall == NULL || fTouch == NULL ||
	    fButtons == NULL) {
		/* What was made is attached to us and stays. */
		IOLog("PiConsoleHID: not enough memory\n");
		return false;
	}
	pe_arm_set_input_handler(received, this);
	return true;
}

/* In the timer interrupt. */
void
PiConsoleHID::received(void *self, const pe_arm_input_t *in)
{
	PiConsoleHID *me = (PiConsoleHID *)self;

	if (me->fHead - me->fTail == EVENTS_WAITING)
		return;
	me->fWaiting[me->fHead % EVENTS_WAITING] = *in;
	me->fHead++;
	thread_call_enter(me->fCall);
}

/* One of these can start while the last is still at work; keep the order. */
void
PiConsoleHID::deliver(thread_call_param_t self, thread_call_param_t)
{
	PiConsoleHID *me = (PiConsoleHID *)self;

	IOLockLock(me->fLock);
	while (me->fTail != me->fHead) {
		pe_arm_input_t in = me->fWaiting[me->fTail % EVENTS_WAITING];

		me->fTail++;
		me->handle(&in);
	}
	IOLockUnlock(me->fLock);
}

/* The PC repeats the time; only a real difference is worth a change. */
static void
set_clock(uint32_t seconds)
{
	clock_sec_t now;
	clock_usec_t us;
	int32_t off;

	clock_get_calendar_microtime(&now, &us);
	off = (int32_t)(seconds - (uint32_t)now);
	if (off > -2 && off < 2)
		return;
	clock_set_calendar_microtime(seconds, 0);
	IOLog("PiConsoleHID: clock set by the PC, from %u to %u\n",
	    (uint32_t)now, seconds);
}

void
PiConsoleHID::keyboard(uint32_t usage, bool down)
{
	int tries;

	if (usage == 0) {
		if (fKeyboard != NULL) {
			fKeyboard->terminate();
			fKeyboard->release();
			fKeyboard = NULL;
			IOLog("PiConsoleHID: Keyboard unplugged\n");
		}
		return;
	}
	if (fKeyboard == NULL) {
		fKeyboard = IOHIDEventService::make(this, "Keyboard",
		    PAGE_DESKTOP, USAGE_KEYBOARD);
		if (fKeyboard == NULL)
			return;
		/* Let iOS find it, or it misses the first keys. */
		for (tries = 0; tries < 40 && !fKeyboard->in_use(); tries++)
			IOSleep(50);
		IOSleep(200);
	}
	fKeyboard->key(PAGE_KEYBOARD, usage, down);
}

void
PiConsoleHID::handle(const pe_arm_input_t *in)
{
	uint32_t changed = CHANGED_POSITION;

	switch (in->kind) {
	case PE_ARM_INPUT_KEY:
		fButtons->key(PAGE_CONSUMER, in->usage, in->down);
		break;
	case PE_ARM_INPUT_KEYBOARD:
		keyboard(in->usage, in->down);
		break;
	case PE_ARM_INPUT_TOUCH:
		if (in->down != fDown)
			changed |= CHANGED_RANGE | CHANGED_TOUCH;
		else if (!in->down)
			break;			/* lifted twice */
		fDown = in->down;
		fTouch->touch(in->x, in->y, in->down, changed);
		break;
	case PE_ARM_INPUT_TURN:
		bcm2835_display_set_turn(in->usage);
		break;
	case PE_ARM_INPUT_CLOCK:
		set_clock(in->seconds);
		break;
	}
}
