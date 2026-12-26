/*
 * Copyright (c) 2000-2007 Apple Computer, Inc. All rights reserved.
 *
 * @APPLE_OSREFERENCE_LICENSE_HEADER_START@
 * 
 * This file contains Original Code and/or Modifications of Original Code
 * as defined in and that are subject to the Apple Public Source License
 * Version 2.0 (the 'License'). You may not use this file except in
 * compliance with the License. The rights granted to you under the License
 * may not be used to create, or enable the creation or redistribution of,
 * unlawful or unlicensed copies of an Apple operating system, or to
 * circumvent, violate, or enable the circumvention or violation of, any
 * terms of an Apple operating system software license agreement.
 * 
 * Please obtain a copy of the License at
 * http://www.opensource.apple.com/apsl/ and read it before using this file.
 * 
 * The Original Code and all software distributed under the License are
 * distributed on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER
 * EXPRESS OR IMPLIED, AND APPLE HEREBY DISCLAIMS ALL SUCH WARRANTIES,
 * INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.
 * Please see the License for the specific language governing rights and
 * limitations under the License.
 * 
 * @APPLE_OSREFERENCE_LICENSE_HEADER_END@
 */

/*
 * PiZXNU: the BCM2835 (Raspberry Pi Zero) platform expert.
 *
 * This first version only matches the root IOPlatformExpertDevice and lets
 * IODTPlatformExpert publish the device tree. It is enough to get past the
 * IOPanicPlatform fallback; the CPU, interrupt-controller and timer provider
 * classes, and the platform's interrupt registration, are the next pieces.
 */

#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>

#define super IODTPlatformExpert

class BCM2835PlatformExpert : public IODTPlatformExpert {
	OSDeclareDefaultStructors(BCM2835PlatformExpert);

public:
	virtual bool start(IOService *provider);
	virtual bool configure(IOService *provider);
	virtual const char *deleteList(void);
	virtual const char *excludeList(void);
};

OSDefineMetaClassAndStructors(BCM2835PlatformExpert, IODTPlatformExpert);

/*
 * Publish every device node below a device-tree node.  IODTPlatformExpert's
 * processTopLevel() only publishes the children of the root; BCM2835 puts all
 * of its on-chip peripherals below /arm-io, so the SDHCI node would otherwise
 * never become an IOKit service and could never be matched by a driver.
 *
 * The new platform nubs are deliberately attached to the platform expert in
 * the service plane, not to their device-tree parent.  IOPlatformDevice's
 * compareName() and getResources() assume their provider is the platform
 * expert.  Their DT-plane parent is still the original device-tree node,
 * because createNub() inherits the registry links.
 */
static void
publishDescendants(IODTPlatformExpert *pe, IORegistryEntry *parent)
{
	OSIterator *kids = parent->getChildIterator(gIODTPlane);
	IORegistryEntry *next;

	if (!kids)
		return;

	while ((next = (IORegistryEntry *)kids->getNextObject()) != NULL) {
		IOService *nub = pe->createNub(next);

		if (!nub)
			continue;

		nub->attach(pe);
		nub->registerService();
		publishDescendants(pe, nub);
	}

	kids->release();
}

/*
 * iOS's configd builds its power settings from this property. Without it, it
 * takes a fallback that changes a read-only dictionary, and crashes. The
 * board always has mains power and can't sleep, so all the timers are off.
 */
static void
publishPowerProfile(void)
{
	static const char *const timers[] = {
		"System Sleep Timer", "Display Sleep Timer", "Disk Sleep Timer",
	};
	IOService *root = (IOService *)IOService::getPMRootDomain();
	OSDictionary *profile = OSDictionary::withCapacity(3);
	OSNumber *never = OSNumber::withNumber(0ULL, 32);

	if (root && profile && never) {
		for (unsigned int i = 0; i < sizeof(timers) / sizeof(timers[0]); i++)
			profile->setObject(timers[i], never);
		root->setProperty("SystemPowerProfileOverrideDict", profile);
	} else {
		IOLog("BCM2835PlatformExpert: no power profile\n");
	}
	if (never)
		never->release();
	if (profile)
		profile->release();
}

bool
BCM2835PlatformExpert::start(IOService *provider)
{
	if (!super::start(provider))
		return false;

	/*
	 * bsd_init's IOKitInitializeTime() waits for an "IORTC" resource (up
	 * to 30 s) before it continues. The BCM2835 has no battery-backed
	 * clock; publish the resource so boot does not stall, and let the
	 * time-of-day methods fall back to the base class's 0. The time comes
	 * later, from the disks (clock_raise_calendar()) and from the PC
	 * (PiConsoleHID).
	 */
	IOService::publishResource("IORTC", NULL);

	publishPowerProfile();

	return true;
}

bool
BCM2835PlatformExpert::configure(IOService *provider)
{
	IORegistryEntry *armio;

	if (!super::configure(provider))
		return false;

	/*
	 * super::configure() has replaced /arm-io with its IOPlatformDevice nub.
	 * Publish the peripherals below it so IOKit can match the SDHCI driver.
	 */
	armio = provider->childFromPath("arm-io", gIODTPlane);
	if (armio) {
		publishDescendants(this, armio);
		armio->release();
	}

	return true;
}

const char *
BCM2835PlatformExpert::deleteList(void)
{
	return "('packages', 'psuedo-usb', 'psuedo-hid', 'multiboot', 'rtas')";
}

const char *
BCM2835PlatformExpert::excludeList(void)
{
	return "('chosen', 'memory', 'openprom', 'AAPL,ROM', 'rom', 'options', 'aliases')";
}
