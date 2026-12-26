/*
 * PiZXNU: tells iOS that no passcode is set, and lets it have a keychain.
 *
 * On an iPod this service keeps the keys that protect files behind the
 * user's passcode, with the help of a secret in the chip. A Pi has no such
 * secret, and we keep no keys: a passcode cannot be set, and nothing on the
 * card is protected. But iOS asks here whether the device is locked, and
 * takes silence for a yes.
 *
 * The keychain encrypts each item with a key of its own, and has this
 * service wrap that key, i.e. encrypt it with the secret one. We only mark
 * it: whoever has the card can read the keychain.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>

#define CALL_OPEN		0
#define CALL_WRAP		10	/* keybag, class; key: marked key */
#define CALL_UNWRAP		11	/* keybag, class; marked key: key */
#define CALL_DEVICE_STATE	17
#define STATE_NO_PASSCODE	3	/* 0 is unlocked, 1 locked */

#define KEY_MAX			64
#define KEY_MARK		0x505a4b00	/* "PZK", then the class */

struct key_mark {
	uint32_t	mark;
	uint32_t	size;		/* of the key that follows */
};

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

	IOReturn		wrap(IOExternalMethodArguments *args);
	IOReturn		unwrap(IOExternalMethodArguments *args);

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
PiKeyStoreUserClient::wrap(IOExternalMethodArguments *args)
{
	uint32_t size = args->structureInputSize;
	key_mark head;

	if (args->scalarInputCount != 2 || args->scalarInput[1] > 0xff ||
	    args->structureInput == NULL || args->structureOutput == NULL ||
	    size == 0 || size > KEY_MAX)
		return kIOReturnBadArgument;
	if (args->structureOutputSize < sizeof(head) + size)
		return kIOReturnNoSpace;
	head.mark = KEY_MARK | (uint32_t)args->scalarInput[1];
	head.size = size;
	bcopy(args->structureInput,
	    (char *)args->structureOutput + sizeof(head), size);
	bcopy(&head, args->structureOutput, sizeof(head));
	args->structureOutputSize = sizeof(head) + size;
	return kIOReturnSuccess;
}

IOReturn
PiKeyStoreUserClient::unwrap(IOExternalMethodArguments *args)
{
	uint32_t size = args->structureInputSize;
	key_mark head;

	if (args->scalarInputCount != 2 || args->structureInput == NULL ||
	    args->structureOutput == NULL || size <= sizeof(head) ||
	    size > sizeof(head) + KEY_MAX)
		return kIOReturnBadArgument;
	bcopy(args->structureInput, &head, sizeof(head));
	size -= sizeof(head);
	if (args->scalarInput[1] > 0xff || head.size != size ||
	    head.mark != (KEY_MARK | (uint32_t)args->scalarInput[1]))
		return kIOReturnNotPermitted;
	if (args->structureOutputSize < size)
		return kIOReturnNoSpace;
	bcopy((const char *)args->structureInput + sizeof(head),
	    args->structureOutput, size);
	args->structureOutputSize = size;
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
	case CALL_WRAP:
		return wrap(args);
	case CALL_UNWRAP:
		return unwrap(args);
	case CALL_DEVICE_STATE:
		if (args->scalarOutputCount < 1)
			return kIOReturnBadArgument;
		args->scalarOutput[0] = STATE_NO_PASSCODE;
		args->scalarOutputCount = 1;
		return kIOReturnSuccess;
	default:
		return kIOReturnUnsupported;	/* everything about passcodes */
	}
}
