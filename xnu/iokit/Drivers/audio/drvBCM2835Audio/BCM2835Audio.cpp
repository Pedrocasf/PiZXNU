/*
 * PiZXNU: iOS's sound device.
 *
 * CoreAudio looks for services of the class IOAudio2Device, and describes
 * them by their properties: streams with a format, and controls. A program
 * maps a stream's ring buffer and a page with the time at which the device
 * last passed the ring's start; from these alone it works out when to write
 * what, and never waits for the kernel. The names, numbers and layouts here
 * are those iOS 4.2.1 uses.
 *
 * iOS's own plug-in, which decides where sound goes, wants the main device to
 * be called "Codec".
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/thread_call.h>
#include "HDMIAudio.h"

#define MIN(a, b)	((a) < (b) ? (a) : (b))
#define CODE(a, b, c, d) \
	((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (d))
#define FIXED64(n)	((uint64_t)(int64_t)(n) << 32)	/* 32.32 */

/* What a program can ask for. */
enum {
	CALL_START		= 0,
	CALL_STOP		= 1,
	CALL_SET_CONTROL	= 2,
	CALL_SET_RATE		= 4,
	CALL_SET_FORMAT		= 5,
	CALL_SET_ACTIVE		= 6,
};
#define MEMORY_STATUS	0u
#define MEMORY_STREAM	0x10000000u	/* plus the stream's number */

/* The page shared with every program. */
struct SoundStatus {
	uint64_t	sample;		/* the device was at this frame ... */
	uint64_t	time;		/* ... at this time */
	uint64_t	seed;		/* another one: start over */
};

/* What a change of a value looks like on a program's port. */
struct SoundNote {
	mach_msg_header_t	header;
	uint32_t		reference;
	uint32_t		count;
	uint32_t		object;
	uint32_t		kind;
	uint32_t		selector, scope, element;
	uint32_t		value[3];
};

#define RING_FRAMES	4096u		/* 93 ms */
#define FRAME_BYTES	4u
/*
 * Sound goes from the programs' ring to the output this long before it is
 * heard, every TICK_US; a program is to be SAFETY_FRAMES ahead of that.
 */
#define LEAD_FRAMES	2048u
#define SAFETY_FRAMES	512u
#define TICK_US		5000u

#define STREAM_OUT	1u
#define CONTROL_VOLUME	2u
#define CONTROL_MUTE	3u
#define CONTROL_JACK	4u
#define CONTROL_OUTPUT	5u
#define CONTROL_INPUT	6u
#define CONTROL_SILENCE	7u		/* iOS's own mute, while it routes */
#define CONTROLS	6u
#define VOLUME_MAX	64u		/* in dB; 0 is silence */

class IOAudio2Device : public IOService {
	OSDeclareDefaultStructors(IOAudio2Device)

public:
	virtual bool		start(IOService *provider);
	virtual IOReturn	newUserClient(task_t task, void *security_id,
				    UInt32 type, OSDictionary *properties,
				    IOUserClient **handler);
	virtual IOReturn	setProperties(OSObject *properties);

	void			attach_client(class PiAudioUserClient *c);
	void			detach_client(class PiAudioUserClient *c);
	IOReturn		play(class PiAudioUserClient *c, bool on);
	IOReturn		set_control(uint32_t control, uint32_t value,
				    uint32_t *result);
	IOMemoryDescriptor	*memory(uint32_t type);

private:
	IOLock			*fLock;
	thread_call_t		fTick;
	class PiAudioUserClient	*fClients;
	IOBufferMemoryDescriptor *fRing, *fStatus;
	uint32_t		fPlaying;	/* programs */
	bool			fTicking;
	uint64_t		fNext;		/* the next tick */
	uint64_t		fCopied;	/* frames handed to the output */
	uint64_t		fPassed;	/* the ring's start, last seen */
	uint32_t		fLoudest, fLate;
	uint32_t		fVolume, fMute, fSilence;
	uint32_t		fGain[VOLUME_MAX + 1];

	static void		tick(thread_call_param_t self,
				    thread_call_param_t);
	void			move(void);
	void			publish_controls(void);
	void			tell(uint32_t object, uint32_t kind,
				    uint32_t selector, uint32_t scope,
				    uint32_t value);
};

/* A program's connection. */
class PiAudioUserClient : public IOUserClient {
	OSDeclareDefaultStructors(PiAudioUserClient)

public:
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

	/* Under the device's lock. */
	PiAudioUserClient	*fNextClient;
	bool			fPlaying;
	mach_port_t		fPort;
	uint32_t		fReference;

private:
	IOAudio2Device		*fDevice;
};

/* ---- The device's description ---- */

static void
set_number(OSDictionary *d, const char *key, uint64_t value, uint32_t bits = 32)
{
	OSNumber *n = OSNumber::withNumber(value, bits);

	if (n != NULL) {
		d->setObject(key, n);
		n->release();
	}
}

/* Puts an object into a dictionary or an array of one, and lets go of it. */
static void
set_and_release(OSDictionary *d, const char *key, OSObject *o)
{
	if (o != NULL) {
		d->setObject(key, o);
		o->release();
	}
}

static OSArray *
array_of(OSObject *a, OSObject *b = NULL)
{
	OSArray *all = OSArray::withCapacity(2);

	if (all != NULL && a != NULL)
		all->setObject(a);
	if (all != NULL && b != NULL)
		all->setObject(b);
	if (a != NULL)
		a->release();
	if (b != NULL)
		b->release();
	return all;
}

/* Signed 16 bits, left and right, 44.1 kHz. */
static OSDictionary *
sound_format(bool range)
{
	OSDictionary *d = OSDictionary::withCapacity(12);

	if (d == NULL)
		return NULL;
	set_number(d, "sample rate", FIXED64(SOUND_RATE), 64);
	set_number(d, "format ID", CODE('l', 'p', 'c', 'm'));
	set_number(d, "format flags", 4 | 8);	/* signed; packed */
	set_number(d, "bytes per packet", FRAME_BYTES);
	set_number(d, "frames per packet", 1);
	set_number(d, "bytes per frame", FRAME_BYTES);
	set_number(d, "channels per frame", 2);
	set_number(d, "bits per channel", 16);
	if (range) {
		set_number(d, "min sample rate", FIXED64(SOUND_RATE), 64);
		set_number(d, "max sample rate", FIXED64(SOUND_RATE), 64);
	}
	return d;
}

static OSDictionary *
sound_stream(void)
{
	OSDictionary *d = OSDictionary::withCapacity(8);

	if (d == NULL)
		return NULL;
	set_number(d, "stream ID", STREAM_OUT);
	set_number(d, "starting channel", 1);
	set_number(d, "buffer mapping options", kIOMapAnywhere);
	set_number(d, "terminal type", CODE('h', 'd', 'm', 'i'));
	set_and_release(d, "current format", sound_format(false));
	set_and_release(d, "available formats", array_of(sound_format(true)));
	return d;
}

/* A control, and the properties of the device that it stands for. */
static OSDictionary *
sound_control(uint32_t id, uint32_t base, uint32_t kind, uint32_t scope,
    uint32_t value, const uint32_t *properties)
{
	OSDictionary *d = OSDictionary::withCapacity(12);
	OSArray *all = OSArray::withCapacity(5);

	if (d == NULL || all == NULL)
		return d;
	set_number(d, "control ID", id);
	set_number(d, "base class", base);
	set_number(d, "class", kind);
	set_number(d, "scope", scope);
	set_number(d, "element", 0);
	set_number(d, "variant", 0);
	set_number(d, "value", value);
	for (; *properties != 0; properties++) {
		OSNumber *n = OSNumber::withNumber(*properties, 32);

		if (n != NULL) {
			all->setObject(n);
			n->release();
		}
	}
	set_and_release(d, "property selectors", all);
	return d;
}

/* A control with one thing to choose. */
static OSDictionary *
sound_source(uint32_t id, uint32_t scope, uint32_t source, const char *name)
{
	static const uint32_t properties[] = { CODE('s', 's', 'r', 'c'),
	    CODE('s', 's', 'c', '#'), CODE('l', 's', 's', 'n'), 0 };
	OSDictionary *d = sound_control(id, CODE('s', 'l', 'c', 't'),
	    CODE('d', 's', 'r', 'c'), scope, source, properties);
	OSDictionary *choice = OSDictionary::withCapacity(3);
	OSString *s = OSString::withCString(name);

	if (d == NULL || choice == NULL)
		return d;
	set_number(choice, "value", source);
	set_number(choice, "kind", 0);
	set_and_release(choice, "name", s);
	set_and_release(d, "selectors", array_of(choice));
	return d;
}

/*
 * iOS's plug-in makes its outputs from these. HDMI is to it a headphone, in a
 * jack that always has one. It asks for the microphones too, and there is no
 * sound from the one it finds.
 */
void
IOAudio2Device::publish_controls(void)
{
	static const uint32_t volume_properties[] = { CODE('v', 'o', 'l', 'm'),
	    CODE('v', 'o', 'l', 'd'), CODE('v', 'd', 'b', '#'),
	    CODE('v', '2', 'd', 'b'), CODE('d', 'b', '2', 'v'), 0 };
	static const uint32_t mute_properties[] =
	    { CODE('m', 'u', 't', 'e'), 0 };
	static const uint32_t jack_properties[] =
	    { CODE('j', 'a', 'c', 'k'), 0 };
	static const uint32_t silence_properties[] =
	    { CODE('d', 'm', 'u', 't'), 0 };
	const uint32_t out = CODE('o', 'u', 't', 'p');
	const uint32_t toggle = CODE('t', 'o', 'g', 'l');
	OSDictionary *range = OSDictionary::withCapacity(4);
	OSArray *all = OSArray::withCapacity(CONTROLS);
	OSDictionary *c[CONTROLS];

	c[0] = sound_control(CONTROL_VOLUME, CODE('l', 'e', 'v', 'l'),
	    CODE('v', 'l', 'm', 'e'), out, fVolume, volume_properties);
	c[1] = sound_control(CONTROL_MUTE, toggle, CODE('m', 'u', 't', 'e'),
	    out, fMute, mute_properties);
	c[2] = sound_control(CONTROL_JACK, toggle, CODE('j', 'a', 'c', 'k'),
	    out, 1, jack_properties);
	c[3] = sound_source(CONTROL_OUTPUT, out, CODE('p', 'h', 'p', 'w'),
	    "Headphones");
	c[4] = sound_source(CONTROL_INPUT, CODE('i', 'n', 'p', 't'),
	    CODE('i', 'm', 'i', 'c'), "Microphone");
	c[5] = sound_control(CONTROL_SILENCE, toggle, CODE('d', 'm', 'u', 't'),
	    out, fSilence, silence_properties);
	/* 1 is the headphone's; a speaker's would be 4. */
	if (c[1] != NULL)
		set_number(c[1], "element", 1);
	if (range != NULL && c[0] != NULL) {
		set_number(c[0], "element", 1);
		set_number(range, "start int value", 0);
		set_number(range, "start db value",
		    FIXED64(-(int32_t)VOLUME_MAX), 64);
		set_number(range, "integer steps", VOLUME_MAX);
		set_number(range, "db per step", FIXED64(1), 64);
		set_and_release(c[0], "range map", array_of(range));
		set_number(c[0], "minimum value", 0);
		set_number(c[0], "maximum value", VOLUME_MAX);
	}
	for (uint32_t i = 0; i < CONTROLS; i++) {
		if (c[i] == NULL)
			continue;
		if (all != NULL)
			all->setObject(c[i]);
		c[i]->release();
	}
	if (all != NULL) {
		setProperty("controls", all);
		all->release();
	}
}

/* ---- The device ---- */

#define super IOService
OSDefineMetaClassAndStructors(IOAudio2Device, IOService)

bool
IOAudio2Device::start(IOService *provider)
{
	uint32_t i;
	uint64_t g;
	OSArray *a;

	if (!super::start(provider))
		return false;
	fLock = IOLockAlloc();
	fTick = thread_call_allocate(tick, this);
	fRing = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
	    kIODirectionInOut | kIOMemoryKernelUserShared,
	    RING_FRAMES * FRAME_BYTES, PAGE_SIZE);
	fStatus = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
	    kIODirectionInOut | kIOMemoryKernelUserShared, PAGE_SIZE,
	    PAGE_SIZE);
	if (fLock == NULL || fTick == NULL || fRing == NULL ||
	    fStatus == NULL) {
		/* What was made stays: this never runs twice. */
		IOLog("IOAudio2Device: not enough memory\n");
		return false;
	}
	bzero(fRing->getBytesNoCopy(), RING_FRAMES * FRAME_BYTES);
	bzero(fStatus->getBytesNoCopy(), PAGE_SIZE);

	/*
	 * 16.16 fractions. iOS's scale is for earphones: its usual volume is
	 * 40 dB down, which from a screen is not heard. So each of its dB is
	 * half a dB here, 0.944061 times as much.
	 */
	for (i = VOLUME_MAX, g = 1ULL << 32; i > 0; i--) {
		fGain[i] = (uint32_t)(g >> 16);
		g = g * 61870 >> 16;
	}
	fGain[0] = 0;
	fVolume = VOLUME_MAX;

	hdmi_audio_init();

	setProperty("device UID", "Codec");
	setProperty("device name", "HDMI");
	setProperty("device manufacturer", "PiZXNU");
	setProperty("transport type", CODE('b', 'l', 't', 'n'), 32);
	setProperty("clock domain", 0ULL, 32);
	setProperty("is running", false);
	setProperty("is private", false);
	setProperty("exclusive access owner", 0xFFFFFFFFULL, 32);
	setProperty("io buffer frame size", RING_FRAMES, 32);
	setProperty("sample rate", FIXED64(SOUND_RATE), 64);
	setProperty("input latency", 0ULL, 32);
	setProperty("output latency", LEAD_FRAMES, 32);
	setProperty("input safety offset", 0ULL, 32);
	setProperty("output safety offset", SAFETY_FRAMES, 32);
	a = array_of(sound_stream());
	if (a != NULL) {
		setProperty("output streams", a);
		a->release();
	}
	a = array_of(NULL);
	if (a != NULL) {
		setProperty("input streams", a);
		a->release();
	}
	publish_controls();
	registerService();
	return true;
}

IOReturn
IOAudio2Device::newUserClient(task_t task, void *security_id, UInt32 type,
    OSDictionary *properties, IOUserClient **handler)
{
	PiAudioUserClient *client = new PiAudioUserClient;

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

/* A program may note here that it has the device to itself. */
IOReturn
IOAudio2Device::setProperties(OSObject *properties)
{
	static const char key[] = "exclusive access owner";
	OSDictionary *d = OSDynamicCast(OSDictionary, properties);
	OSNumber *n;

	if (d == NULL)
		return kIOReturnBadArgument;
	n = OSDynamicCast(OSNumber, d->getObject(key));
	if (n == NULL)
		return kIOReturnUnsupported;
	setProperty(key, n->unsigned32BitValue(), 32);
	tell(0, CODE('p', 'r', 'o', 'p'), CODE('o', 'i', 'n', 'k'),
	    CODE('g', 'l', 'o', 'b'), n->unsigned32BitValue());
	return kIOReturnSuccess;
}

void
IOAudio2Device::attach_client(PiAudioUserClient *c)
{
	IOLockLock(fLock);
	c->fNextClient = fClients;
	fClients = c;
	IOLockUnlock(fLock);
}

void
IOAudio2Device::detach_client(PiAudioUserClient *c)
{
	PiAudioUserClient **p;

	play(c, false);
	IOLockLock(fLock);
	for (p = &fClients; *p != NULL && *p != c; p = &(*p)->fNextClient)
		;
	if (*p != NULL)
		*p = c->fNextClient;
	IOLockUnlock(fLock);
}

IOMemoryDescriptor *
IOAudio2Device::memory(uint32_t type)
{
	switch (type) {
	case MEMORY_STATUS:
		return fStatus;
	case MEMORY_STREAM + STREAM_OUT:
		return fRing;
	default:
		return NULL;
	}
}

void
IOAudio2Device::tell(uint32_t object, uint32_t kind, uint32_t selector,
    uint32_t scope, uint32_t value)
{
	PiAudioUserClient *c;
	SoundNote note;

	IOLockLock(fLock);
	for (c = fClients; c != NULL; c = c->fNextClient) {
		if (c->fPort == MACH_PORT_NULL)
			continue;
		bzero(&note, sizeof(note));
		note.header.msgh_bits =
		    MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
		note.header.msgh_size = sizeof(note);
		note.header.msgh_remote_port = c->fPort;
		note.reference = c->fReference;
		note.count = 1;
		note.object = object;
		note.kind = kind;
		note.selector = selector;
		note.scope = scope;
		note.value[0] = value;
		/* A program that does not read its port misses it. */
		mach_msg_send_from_kernel_with_options(&note.header,
		    sizeof(note), MACH_SEND_TIMEOUT, 0);
	}
	IOLockUnlock(fLock);
}

IOReturn
IOAudio2Device::set_control(uint32_t control, uint32_t value, uint32_t *result)
{
	IOLockLock(fLock);
	switch (control) {
	case CONTROL_VOLUME:
		if ((int32_t)value < 0)
			value = 0;
		fVolume = value = MIN(value, VOLUME_MAX);
		break;
	case CONTROL_MUTE:
		fMute = value = value != 0;
		break;
	case CONTROL_SILENCE:
		fSilence = value = value != 0;
		break;
	case CONTROL_OUTPUT:
	case CONTROL_INPUT:
		break;			/* there is only one of each */
	default:
		IOLockUnlock(fLock);
		return kIOReturnBadArgument;
	}
	publish_controls();
	IOLockUnlock(fLock);
	*result = value;
	/* For this kind the value is where others have the selector. */
	tell(control, CODE('c', 'v', 'a', 'l'), value, 0, 0);
	return kIOReturnSuccess;
}

IOReturn
IOAudio2Device::play(PiAudioUserClient *c, bool on)
{
	SoundStatus *status = (SoundStatus *)fStatus->getBytesNoCopy();
	bool changed = false;

	IOLockLock(fLock);
	if (c->fPlaying == on) {
		IOLockUnlock(fLock);
		return kIOReturnSuccess;
	}
	c->fPlaying = on;
	fPlaying += on ? 1 : -1;
	if (on && fPlaying == 1) {
		bzero(fRing->getBytesNoCopy(), RING_FRAMES * FRAME_BYTES);
		fCopied = fPassed = 0;
		fLoudest = fLate = 0;
		if (!hdmi_audio_start()) {
			c->fPlaying = false;
			fPlaying = 0;
			IOLockUnlock(fLock);
			return kIOReturnNotReady;
		}
		status->sample = 0;
		status->time = mach_absolute_time();
		status->seed++;
		/* The output is silent for the first LEAD_FRAMES. */
		fNext = mach_absolute_time();
		if (!fTicking) {
			fTicking = true;
			thread_call_enter(fTick);
		}
		changed = true;
	} else if (!on && fPlaying == 0) {
		hdmi_audio_stop();
		IOLog("IOAudio2Device: played %u frames, loudest %u, "
		    "late %u times\n", (uint32_t)fCopied, fLoudest, fLate);
		changed = true;
	}
	if (changed)
		setProperty("is running", on);
	IOLockUnlock(fLock);
	if (changed)
		tell(0, on ? CODE('g', 'o', 'i', 'n') :
		    CODE('h', 'a', 'l', 't'), 0, 0, on);
	return kIOReturnSuccess;
}

void
IOAudio2Device::tick(thread_call_param_t self, thread_call_param_t)
{
	IOAudio2Device *me = (IOAudio2Device *)self;
	uint64_t now, step;

	IOLockLock(me->fLock);
	if (me->fPlaying == 0) {
		me->fTicking = false;
	} else {
		me->move();
		now = mach_absolute_time();
		nanoseconds_to_absolutetime(TICK_US * 1000ULL,
		    (AbsoluteTime *)&step);
		me->fNext += step;
		if (me->fNext <= now)
			me->fNext = now + step;
		thread_call_enter_delayed(me->fTick,
		    *(AbsoluteTime *)&me->fNext);
	}
	IOLockUnlock(me->fLock);
}

/*
 * Moves what is due from the programs' ring to the output, and leaves silence
 * behind. To the programs the device is where this copy is: LEAD_FRAMES ahead
 * of what is heard, which they know as its latency.
 */
void
IOAudio2Device::move(void)
{
	SoundStatus *status = (SoundStatus *)fStatus->getBytesNoCopy();
	int16_t *ring = (int16_t *)fRing->getBytesNoCopy();
	uint64_t heard = hdmi_audio_position();
	uint64_t now = mach_absolute_time(), back;
	uint32_t gain = fMute || fSilence ? 0 : fGain[fVolume];
	int16_t out[2 * 128];

	if (heard > fCopied + LEAD_FRAMES) {
		/* Too late: what was due then is lost. */
		fLate++;
		fCopied = heard - LEAD_FRAMES;
	}
	while (fCopied < heard) {
		uint32_t slot = (uint32_t)(fCopied % RING_FRAMES);
		uint32_t n = MIN(RING_FRAMES - slot, 128u), i;
		int16_t *from = ring + 2 * slot;

		if (n > heard - fCopied)
			n = (uint32_t)(heard - fCopied);
		for (i = 0; i < 2 * n; i++) {
			int32_t s = from[i];
			uint32_t size;

			s = s * (int32_t)(gain >> 2) >> 14;
			size = s < 0 ? -s : s;
			if (size > fLoudest)
				fLoudest = size;
			out[i] = (int16_t)s;
			from[i] = 0;
		}
		hdmi_audio_write(fCopied + LEAD_FRAMES, out, n);
		fCopied += n;
	}
	if (heard - fPassed >= RING_FRAMES) {
		fPassed = heard - heard % RING_FRAMES;
		nanoseconds_to_absolutetime((heard - fPassed) * 1000000000ULL /
		    SOUND_RATE, (AbsoluteTime *)&back);
		status->sample = fPassed;
		status->time = now - back;
	}
}

/* ---- A program's connection ---- */

#undef super
#define super IOUserClient
OSDefineMetaClassAndStructors(PiAudioUserClient, IOUserClient)

bool
PiAudioUserClient::start(IOService *provider)
{
	if (!super::start(provider))
		return false;
	fDevice = OSDynamicCast(IOAudio2Device, provider);
	if (fDevice == NULL)
		return false;
	fDevice->attach_client(this);
	return true;
}

void
PiAudioUserClient::stop(IOService *provider)
{
	if (fDevice != NULL)
		fDevice->detach_client(this);
	super::stop(provider);
}

void
PiAudioUserClient::free(void)
{
	if (fPort != MACH_PORT_NULL)
		releaseNotificationPort(fPort);
	super::free();
}

IOReturn
PiAudioUserClient::clientClose(void)
{
	fDevice->play(this, false);
	terminate();
	return kIOReturnSuccess;
}

IOReturn
PiAudioUserClient::registerNotificationPort(mach_port_t port, UInt32 type,
    io_user_reference_t reference)
{
	mach_port_t old;

	(void)type;
	fDevice->play(this, false);
	/* Off the list, so that nothing is sent meanwhile. */
	fDevice->detach_client(this);
	old = fPort;
	fPort = port;
	fReference = (uint32_t)reference;
	fDevice->attach_client(this);
	if (old != MACH_PORT_NULL)
		releaseNotificationPort(old);
	return kIOReturnSuccess;
}

IOReturn
PiAudioUserClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
    IOMemoryDescriptor **memory)
{
	IOMemoryDescriptor *m = fDevice->memory(type);

	if (m == NULL)
		return kIOReturnBadArgument;
	m->retain();			/* the caller lets go of it */
	*options = 0;
	*memory = m;
	return kIOReturnSuccess;
}

IOReturn
PiAudioUserClient::setProperties(OSObject *properties)
{
	return fDevice->setProperties(properties);
}

IOReturn
PiAudioUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch,
    OSObject *target, void *reference)
{
	uint32_t value;
	uint64_t rate;
	IOReturn err;

	(void)dispatch;
	(void)target;
	(void)reference;
	switch (selector) {
	case CALL_START:
		return fDevice->play(this, true);
	case CALL_STOP:
		return fDevice->play(this, false);
	case CALL_SET_CONTROL:
		if (args->scalarInputCount < 2)
			return kIOReturnBadArgument;
		err = fDevice->set_control((uint32_t)args->scalarInput[0],
		    (uint32_t)args->scalarInput[1], &value);
		if (err == kIOReturnSuccess && args->scalarOutputCount >= 1)
			args->scalarOutput[0] = value;
		return err;
	case CALL_SET_RATE:
	case CALL_SET_FORMAT:
		/* The rate comes first in a format too. There is only one. */
		if (args->structureInput == NULL ||
		    args->structureInputSize < sizeof(rate))
			return kIOReturnBadArgument;
		bcopy(args->structureInput, &rate, sizeof(rate));
		return rate == FIXED64(SOUND_RATE) ? kIOReturnSuccess :
		    kIOReturnUnsupported;
	case CALL_SET_ACTIVE:
		return kIOReturnSuccess;
	default:
		IOLog("IOAudio2Device: call %u is not supported\n", selector);
		return kIOReturnUnsupported;
	}
}
