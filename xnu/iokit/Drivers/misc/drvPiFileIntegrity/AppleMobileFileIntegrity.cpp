/*
 * PiZXNU: tells iOS which entitlements a program has.
 *
 * Entitlements are a property list in a program's code signature: what its
 * maker allows it to ask of others. A server asks this service about the
 * program that sent it a message, as in Safari handing a profile to
 * profiled.
 *
 * On an iPod this service also decides which programs may run at all. Ours
 * does not: the signature is where the entitlements are read from, but no
 * one checks who signed it.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSSerialize.h>
#include <libkern/c++/OSUnserialize.h>

/* Takes the audit token of the program; gives XML, or nothing. */
#define CALL_ENTITLEMENTS	1
#define TOKEN_WORDS		8
#define TOKEN_PID		5

#define ENTITLEMENTS_MAX	16384

extern "C" int	proc_copy_entitlements(int pid, char *text, size_t size);

class AppleMobileFileIntegrity : public IOService {
	OSDeclareDefaultStructors(AppleMobileFileIntegrity)

public:
	virtual bool		start(IOService *provider);
	virtual IOReturn	newUserClient(task_t task, void *security_id,
				    UInt32 type, OSDictionary *properties,
				    IOUserClient **handler);
};

class PiFileIntegrityUserClient : public IOUserClient {
	OSDeclareDefaultStructors(PiFileIntegrityUserClient)

	IOReturn		entitlements(IOExternalMethodArguments *args);

public:
	virtual IOReturn	clientClose(void);
	virtual IOReturn	externalMethod(uint32_t selector,
				    IOExternalMethodArguments *args,
				    IOExternalMethodDispatch *dispatch,
				    OSObject *target, void *reference);
};

OSDefineMetaClassAndStructors(AppleMobileFileIntegrity, IOService)
OSDefineMetaClassAndStructors(PiFileIntegrityUserClient, IOUserClient)

bool
AppleMobileFileIntegrity::start(IOService *provider)
{
	if (!IOService::start(provider))
		return false;
	registerService();
	return true;
}

IOReturn
AppleMobileFileIntegrity::newUserClient(task_t task, void *security_id,
    UInt32 type, OSDictionary *properties, IOUserClient **handler)
{
	PiFileIntegrityUserClient *client = new PiFileIntegrityUserClient;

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
PiFileIntegrityUserClient::clientClose(void)
{
	terminate();
	return kIOReturnSuccess;
}

IOReturn
PiFileIntegrityUserClient::entitlements(IOExternalMethodArguments *args)
{
	const uint32_t *token = (const uint32_t *)args->structureInput;
	uint32_t room = args->structureOutputSize;
	IOReturn result = kIOReturnSuccess;
	OSSerialize *xml;
	OSObject *list;
	char *text;
	int size;

	if (token == NULL ||
	    args->structureInputSize != TOKEN_WORDS * sizeof(*token) ||
	    args->structureOutput == NULL)
		return kIOReturnBadArgument;
	args->structureOutputSize = 0;

	text = (char *)IOMalloc(ENTITLEMENTS_MAX + 1);
	if (text == NULL)
		return kIOReturnNoMemory;
	size = proc_copy_entitlements(token[TOKEN_PID], text, ENTITLEMENTS_MAX);
	if (size > 0) {
		/* Written anew, it is shorter, and well-formed. */
		text[size] = '\0';
		list = OSUnserializeXML(text);
		xml = OSSerialize::withCapacity(4096);
		if (xml == NULL)
			result = kIOReturnNoMemory;
		else if (OSDynamicCast(OSDictionary, list) == NULL ||
		    !list->serialize(xml))
			result = kIOReturnBadArgument;
		else if (xml->getLength() > room)
			result = kIOReturnNoSpace;
		else {
			bcopy(xml->text(), args->structureOutput,
			    xml->getLength());
			args->structureOutputSize = xml->getLength();
		}
		if (xml != NULL)
			xml->release();
		if (list != NULL)
			list->release();
	}
	IOFree(text, ENTITLEMENTS_MAX + 1);
	return result;
}

IOReturn
PiFileIntegrityUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *args, IOExternalMethodDispatch *dispatch,
    OSObject *target, void *reference)
{
	(void)dispatch;
	(void)target;
	(void)reference;
	if (selector == CALL_ENTITLEMENTS)
		return entitlements(args);
	IOLog("AppleMobileFileIntegrity: call %u is not supported\n",
	    (unsigned int)selector);
	return kIOReturnUnsupported;
}
