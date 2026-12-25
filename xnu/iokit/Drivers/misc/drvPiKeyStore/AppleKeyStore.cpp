/*
 * PiZXNU: tells iOS that no passcode is set.
 *
 * On an iPod this service keeps the keys that protect files behind the
 * user's passcode, with the help of a secret in the chip. A Pi has no such
 * secret, and we keep no keys: a passcode cannot be set, and nothing on the
 * card is protected. But iOS asks here whether the device is locked, and
 * takes silence for a yes.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>

#define CALL_OPEN		0
#define CALL_DEVICE_STATE	17
#define STATE_NO_PASSCODE	3	/* 0 is unlocked, 1 locked */

class AppleKeyStore : public IOService {
	OSDeclareDefaultStructors(AppleKeyStore)

public:
	virtual bool		start(IOService *provider);
	virtual IOReturn	newUserClient(task_t task, void *security_id,
				    UInt32 type, OSDictionary *properties,
				    IOUserClient **handler);
};

class PiKeyStoreUserClient : public IOUserClient {
	OSDeclareDefaultStructors(PiKeyStoreUserClient)

public:
	virtual IOReturn	clientClose(void);
	virtual IOReturn	externalMethod(uint32_t selector,
				    IOExternalMethodArguments *args,
				    IOExternalMethodDispatch *dispatch,
				    OSObject *target, void *reference);
};

OSDefineMetaClassAndStructors(AppleKeyStore, IOService)
OSDefineMetaClassAndStructors(PiKeyStoreUserClient, IOUserClient)

bool
AppleKeyStore::start(IOService *provider)
{
	if (!IOService::start(provider))
		return false;
	registerService();
	return true;
}

IOReturn
AppleKeyStore::newUserClient(task_t task, void *security_id, UInt32 type,
    OSDictionary *properties, IOUserClient **handler)
{
	PiKeyStoreUserClient *client = new PiKeyStoreUserClient;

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
	*handler = client;
	return kIOReturnSuccess;
}

IOReturn
PiKeyStoreUserClient::clientClose(void)
{
	terminate();
	return kIOReturnSuccess;
}

IOReturn
PiKeyStoreUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch,
    OSObject *target, void *reference)
{
	(void)dispatch;
	(void)target;
	(void)reference;
	switch (selector) {
	case CALL_OPEN:
		return kIOReturnSuccess;
	case CALL_DEVICE_STATE:
		if (args->scalarOutputCount < 1)
			return kIOReturnBadArgument;
		args->scalarOutput[0] = STATE_NO_PASSCODE;
		args->scalarOutputCount = 1;
		return kIOReturnSuccess;
	default:
		return kIOReturnUnsupported;	/* everything about keys */
	}
}
