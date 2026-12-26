/*
 * PiZXNU: an Ethernet interface for iOS, over the console's USB cable.
 *
 * pexpert's console code (pexpert/arm/console_net.h) carries Ethernet frames
 * to and from tools/piload on a PC, which stands for a router. Here they get
 * to the network stack, as en0. It has a carrier while piload shares the PC's
 * network.
 *
 * iOS's configd names, and then configures, the interfaces it finds in the
 * I/O registry: an IONetworkInterface, below a controller with its address.
 * The names of the classes and properties are those of Apple's
 * IONetworkingFamily, a kernel extension that is not part of xnu; this has
 * none of its code. The driver matches once BSD is up (the resource IOBSD), as
 * the network stack starts after I/O Kit.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
extern "C" {
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/sockio.h>
#include <sys/kern_event.h>
#include <sys/kpi_mbuf.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <net/if_types.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <net/kpi_interface.h>
#include <net/bpf.h>
#include <kern/thread_call.h>

/* bsd/net/ether_if_module.c */
errno_t	ether_demux(ifnet_t, mbuf_t, char *, protocol_family_t *);
errno_t	ether_add_proto(ifnet_t, protocol_family_t,
	    const struct ifnet_demux_desc *, u_int32_t);
errno_t	ether_del_proto(ifnet_t, protocol_family_t);
errno_t	ether_frameout(ifnet_t, mbuf_t *, const struct sockaddr *,
	    const char *, const char *);
errno_t	ether_check_multi(ifnet_t, const struct sockaddr *);
}
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <pexpert/arm/console_net.h>

#define RECEIVE_SLOTS	128u		/* a power of 2 */
#define SEND_WAITING	256u
#define HEADER		14u

/* A made-up address, marked as locally administered. */
static const uint8_t pi_address[6] = { 0x02, 0x50, 0x69, 0x5a, 0x4e, 0x55 };
static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

class IONetworkInterface : public IOService {
	OSDeclareDefaultStructors(IONetworkInterface)
};

class IOEthernetInterface : public IONetworkInterface {
	OSDeclareDefaultStructors(IOEthernetInterface)
};

/* configd opens this, to name interfaces without a unit number. */
class IONetworkStack : public IOService {
	OSDeclareDefaultStructors(IONetworkStack)

public:
	virtual IOReturn	newUserClient(task_t task, void *security_id,
				    UInt32 type, OSDictionary *properties,
				    IOUserClient **handler);
};

class IONetworkStackUserClient : public IOUserClient {
	OSDeclareDefaultStructors(IONetworkStackUserClient)

public:
	virtual IOReturn	clientClose(void);
};

class PiNetwork : public IOService {
	OSDeclareDefaultStructors(PiNetwork)

public:
	virtual bool		start(IOService *provider);

private:
	struct Slot {
		uint32_t	length;
		uint8_t		frame[PE_ARM_NET_FRAME_MAX];
	};

	ifnet_t			fInterface;
	Slot *			fSlots;
	volatile uint32_t	fHead, fTail;	/* free-running */
	volatile int		fUp;		/* the PC's network */
	int			fShown;		/* and what the stack knows */
	uint32_t		fDropped;
	thread_call_t		fReceiveCall, fSendCall;
	IOLock *		fSendLock, *fReceiveLock;
	mbuf_t			fFirst, fLast;
	uint32_t		fWaiting;
	uint8_t			fSendFrame[PE_ARM_NET_FRAME_MAX];

	bool			attachInterface(void);
	bool			publish(void);
	void			sendWaiting(void);
	void			showLink(void);
	void			receiveWaiting(void);

	static void		linkChanged(void *self, int up);
	static void		frameArrived(void *self, const uint8_t *frame,
				    uint32_t length);
	static void		roomAgain(void *self);
	static void		receive(thread_call_param_t self,
				    thread_call_param_t);
	static void		sendAgain(thread_call_param_t self,
				    thread_call_param_t);
	static errno_t		output(ifnet_t interface, mbuf_t packet);
	static errno_t		control(ifnet_t interface, unsigned long request,
				    void *data);
	static const pe_arm_net_handler_t handler;
};

OSDefineMetaClassAndStructors(IONetworkInterface, IOService)
OSDefineMetaClassAndStructors(IOEthernetInterface, IONetworkInterface)
OSDefineMetaClassAndStructors(IONetworkStack, IOService)
OSDefineMetaClassAndStructors(IONetworkStackUserClient, IOUserClient)
OSDefineMetaClassAndStructors(PiNetwork, IOService)

const pe_arm_net_handler_t PiNetwork::handler = {
	linkChanged, frameArrived, roomAgain
};

IOReturn
IONetworkStack::newUserClient(task_t task, void *security_id, UInt32 type,
    OSDictionary *, IOUserClient **handler)
{
	IONetworkStackUserClient *client = new IONetworkStackUserClient;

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
		return kIOReturnNoResources;
	}
	*handler = client;
	return kIOReturnSuccess;
}

IOReturn
IONetworkStackUserClient::clientClose(void)
{
	terminate();
	return kIOReturnSuccess;
}

bool
PiNetwork::start(IOService *provider)
{
	if (!IOService::start(provider))
		return false;
	fSlots = (Slot *)IOMalloc(RECEIVE_SLOTS * sizeof(Slot));
	fSendLock = IOLockAlloc();
	fReceiveLock = IOLockAlloc();
	fReceiveCall = thread_call_allocate(receive, this);
	fSendCall = thread_call_allocate(sendAgain, this);
	if (fSlots == NULL || fSendLock == NULL || fReceiveLock == NULL ||
	    fReceiveCall == NULL || fSendCall == NULL || !attachInterface() || !publish()) {
		IOLog("PiNetwork: no network interface\n");
		return false;
	}
	pe_arm_set_net_handler(&handler, this);
	return true;
}

bool
PiNetwork::attachInterface(void)
{
	struct ifnet_init_params params;
	struct sockaddr_dl address;

	bzero(&params, sizeof(params));
	params.uniqueid = pi_address;
	params.uniqueid_len = sizeof(pi_address);
	params.name = "en";
	params.unit = 0;
	params.family = IFNET_FAMILY_ETHERNET;
	params.type = IFT_ETHER;
	params.output = output;
	params.demux = ether_demux;
	params.add_proto = ether_add_proto;
	params.del_proto = ether_del_proto;
	params.check_multi = ether_check_multi;
	params.framer = ether_frameout;
	params.softc = this;
	params.ioctl = control;
	params.broadcast_addr = broadcast;
	params.broadcast_len = sizeof(broadcast);
	if (ifnet_allocate(&params, &fInterface) != 0)
		return false;
	ifnet_set_mtu(fInterface, ETHERMTU);
	ifnet_set_addrlen(fInterface, sizeof(pi_address));
	ifnet_set_hdrlen(fInterface, HEADER);
	ifnet_set_baudrate(fInterface, 12000000);
	ifnet_set_flags(fInterface,
	    IFF_BROADCAST | IFF_SIMPLEX | IFF_NOTRAILERS | IFF_MULTICAST,
	    IFF_BROADCAST | IFF_SIMPLEX | IFF_NOTRAILERS | IFF_MULTICAST);

	bzero(&address, sizeof(address));
	address.sdl_len = sizeof(address);
	address.sdl_family = AF_LINK;
	address.sdl_type = IFT_ETHER;
	address.sdl_alen = sizeof(pi_address);
	bcopy(pi_address, address.sdl_data, sizeof(pi_address));
	if (ifnet_attach(fInterface, &address) != 0)
		return false;
	bpfattach(fInterface, DLT_EN10MB, HEADER);
	return true;
}

/* What configd reads. */
bool
PiNetwork::publish(void)
{
	IOEthernetInterface *interface = new IOEthernetInterface;
	IONetworkStack *stack = new IONetworkStack;
	OSData *data;

	if (interface == NULL || stack == NULL || !interface->init() ||
	    !stack->init())
		return false;
	data = OSData::withBytes(pi_address, sizeof(pi_address));
	if (data == NULL)
		return false;
	setProperty("IOMACAddress", data);
	data->release();
	setProperty("IOBuiltin", true);

	interface->setProperty("BSD Name", "en0");
	interface->setProperty("IOInterfaceNamePrefix", "en");
	interface->setProperty("IOInterfaceUnit", 0ULL, 32);
	interface->setProperty("IOInterfaceType", IFT_ETHER, 32);
	interface->setProperty("IOMediaAddressLength", 6, 32);
	interface->setProperty("IOMediaHeaderLength", HEADER, 32);
	interface->setProperty("IOMaxTransferUnit", ETHERMTU, 32);
	interface->setProperty("IOPrimaryInterface", true);
	interface->setProperty("IOBuiltin", true);
	interface->setLocation("0");
	if (!interface->attach(this) || !interface->start(this) ||
	    !stack->attach(this) || !stack->start(this))
		return false;
	registerService();
	interface->registerService();
	stack->registerService();
	return true;
}

/* ---- From the console, with interrupts off ---- */

void
PiNetwork::linkChanged(void *self, int up)
{
	PiNetwork *me = (PiNetwork *)self;

	me->fUp = up;
	thread_call_enter(me->fReceiveCall);
	thread_call_enter(me->fSendCall);
}

void
PiNetwork::frameArrived(void *self, const uint8_t *frame, uint32_t length)
{
	PiNetwork *me = (PiNetwork *)self;
	Slot *slot = &me->fSlots[me->fHead % RECEIVE_SLOTS];

	if (me->fHead - me->fTail == RECEIVE_SLOTS) {
		me->fDropped++;
		return;
	}
	slot->length = length;
	bcopy(frame, slot->frame, length);
	me->fHead++;
	thread_call_enter(me->fReceiveCall);
}

void
PiNetwork::roomAgain(void *self)
{
	thread_call_enter(((PiNetwork *)self)->fSendCall);
}

/* ---- In a thread ---- */

void
PiNetwork::showLink(void)
{
	int up = fUp;

	if (up == fShown)
		return;
	fShown = up;
	IOLog("PiNetwork: the PC's network is %s\n", up ? "up" : "down");
	struct {
		struct kern_event_msg	header;
		uint32_t		family;
		uint32_t		unit;
		char			name[IFNAMSIZ];
	} event;

	bzero(&event, sizeof(event));
	event.header.total_size = sizeof(event);
	event.header.vendor_code = KEV_VENDOR_APPLE;
	event.header.kev_class = KEV_NETWORK_CLASS;
	event.header.kev_subclass = KEV_DL_SUBCLASS;
	event.header.event_code = up ? KEV_DL_LINK_ON : KEV_DL_LINK_OFF;
	event.family = ifnet_family(fInterface);
	event.unit = ifnet_unit(fInterface);
	strlcpy(event.name, ifnet_name(fInterface), sizeof(event.name));
	ifnet_event(fInterface, &event.header);
}

/*
 * One of these can start while the last is still at work, as that may wait
 * for memory. Only one may take frames out: with two, fTail gets past fHead,
 * and the loop goes on until the kernel has no packet left. The other leaves
 * its frame to the first, which looks again after it has let go.
 */
void
PiNetwork::receive(thread_call_param_t self, thread_call_param_t)
{
	PiNetwork *me = (PiNetwork *)self;

	do {
		if (!IOLockTryLock(me->fReceiveLock))
			return;
		me->showLink();
		me->receiveWaiting();
		IOLockUnlock(me->fReceiveLock);
	} while (me->fTail != me->fHead || me->fUp != me->fShown);
}

void
PiNetwork::receiveWaiting(void)
{
	struct ifnet_stat_increment_param stats;
	mbuf_t first = NULL, last = NULL, packet;

	bzero(&stats, sizeof(stats));
	while (fTail != fHead) {
		Slot *slot = &fSlots[fTail % RECEIVE_SLOTS];
		uint32_t length = slot->length;
		uint8_t *data;

		/* Don't wait for a packet while holding some. */
		packet = NULL;
		if (mbuf_getpacket(first ? MBUF_DONTWAIT : MBUF_WAITOK,
		    &packet) != 0) {
			if (first)
				break;		/* receive() goes on */
			stats.errors_in++;
			fTail++;
			continue;
		}
		/* Two bytes further, the IP header is aligned. */
		data = (uint8_t *)mbuf_data(packet) + 2;
		bcopy(slot->frame, data, length);
		fTail++;
		mbuf_setdata(packet, data, length);
		mbuf_pkthdr_setlen(packet, length);
		mbuf_pkthdr_setrcvif(packet, fInterface);
		bpf_tap_in(fInterface, DLT_EN10MB, packet, NULL, 0);
		mbuf_pkthdr_setheader(packet, data);
		mbuf_setdata(packet, data + HEADER, length - HEADER);
		mbuf_pkthdr_setlen(packet, length - HEADER);
		if (last)
			mbuf_setnextpkt(last, packet);
		else
			first = packet;
		last = packet;
		stats.packets_in++;
		stats.bytes_in += length;
	}
	if (first)
		ifnet_input(fInterface, first, &stats);
}

errno_t
PiNetwork::output(ifnet_t interface, mbuf_t packet)
{
	PiNetwork *me = (PiNetwork *)ifnet_softc(interface);
	mbuf_t next;

	IOLockLock(me->fSendLock);
	for (; packet; packet = next) {
		next = mbuf_nextpkt(packet);
		mbuf_setnextpkt(packet, NULL);
		if (!me->fUp || me->fWaiting == SEND_WAITING) {
			mbuf_freem(packet);
			ifnet_stat_increment_out(interface, 0, 0, 1);
			continue;
		}
		bpf_tap_out(interface, DLT_EN10MB, packet, NULL, 0);
		if (me->fLast)
			mbuf_setnextpkt(me->fLast, packet);
		else
			me->fFirst = packet;
		me->fLast = packet;
		me->fWaiting++;
	}
	me->sendWaiting();
	IOLockUnlock(me->fSendLock);
	return 0;
}

void
PiNetwork::sendAgain(thread_call_param_t self, thread_call_param_t)
{
	PiNetwork *me = (PiNetwork *)self;

	IOLockLock(me->fSendLock);
	me->sendWaiting();
	IOLockUnlock(me->fSendLock);
}

/* Without a network, pe_arm_net_send() takes a frame and drops it. */
void
PiNetwork::sendWaiting(void)
{
	while (fFirst) {
		mbuf_t packet = fFirst;
		size_t length = mbuf_pkthdr_len(packet);

		if (length <= sizeof(fSendFrame) &&
		    mbuf_copydata(packet, 0, length, fSendFrame) == 0 &&
		    !pe_arm_net_send(fSendFrame, length))
			break;		/* roomAgain() goes on */
		ifnet_stat_increment_out(fInterface, 1, length, 0);
		fFirst = mbuf_nextpkt(packet);
		if (fFirst == NULL)
			fLast = NULL;
		fWaiting--;
		mbuf_setnextpkt(packet, NULL);
		mbuf_freem(packet);
	}
}

errno_t
PiNetwork::control(ifnet_t interface, unsigned long request, void *data)
{
	PiNetwork *me = (PiNetwork *)ifnet_softc(interface);

	switch (request) {
	case SIOCSIFFLAGS:
		ifnet_set_flags(interface,
		    (ifnet_flags(interface) & IFF_UP) ? IFF_RUNNING : 0,
		    IFF_RUNNING);
		return 0;
	case SIOCGIFMEDIA: {
		struct ifmediareq *media = (struct ifmediareq *)data;
		int kind = IFM_ETHER | IFM_AUTO;

		media->ifm_current = media->ifm_active = kind;
		media->ifm_mask = 0;
		media->ifm_status = IFM_AVALID | (me->fUp ? IFM_ACTIVE : 0);
		if (media->ifm_count > 0 && media->ifm_ulist != 0 &&
		    copyout(&kind, CAST_USER_ADDR_T(media->ifm_ulist),
		    sizeof(kind)) != 0)
			return EFAULT;
		media->ifm_count = 1;
		return 0;
	}
	case SIOCSIFMEDIA:
	case SIOCADDMULTI:
	case SIOCDELMULTI:
		return 0;
	case SIOCSIFMTU: {
		struct ifreq *wanted = (struct ifreq *)data;

		if (wanted->ifr_mtu < 576 || wanted->ifr_mtu > ETHERMTU)
			return EINVAL;
		return ifnet_set_mtu(interface, wanted->ifr_mtu);
	}
	default:
		return EOPNOTSUPP;
	}
}
