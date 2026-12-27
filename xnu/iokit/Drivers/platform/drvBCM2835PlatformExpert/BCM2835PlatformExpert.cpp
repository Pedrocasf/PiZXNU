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

extern "C" {
#include <pexpert/pexpert.h>
extern int	pe_arm_mbox_call(uint32_t *msg, uint32_t len);
}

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

#define TAG_CLOCK_RATE		0x00030002u
#define TAG_TEMPERATURE		0x00030006u
#define TAG_THROTTLED		0x00030046u
#define TAG_SET_TURBO		0x00038009u
#define TAG_ANSWERED		0x80000000u
#define CLOCK_ARM		3u
#define CLOCK_CORE		4u

/* Asks the firmware for one value; 0 if it doesn't know. */
static uint32_t
askFirmware(uint32_t tag, uint32_t which, int answer)
{
	uint32_t m[] = { 0, 0, tag, 8, 4, which, 0, 0 };

	if (pe_arm_mbox_call(m, sizeof(m)) != 0 || !(m[4] & TAG_ANSWERED))
		return 0;
	return m[5 + answer];
}

/*
 * With the boot argument clocks=SECONDS, for long tests: the clocks, the
 * temperature and the firmware's note of low voltage and throttling (0 is
 * good), so often.
 */
static void
watchClocks(void *seconds)
{
	for (;;) {
		IOSleep((uint32_t)(uintptr_t)seconds * 1000);
		IOLog("clocks: ARM %u MHz, core %u MHz, %u mC, throttled %x\n",
		    (unsigned int)(askFirmware(TAG_CLOCK_RATE, CLOCK_ARM, 1) / 1000000),
		    (unsigned int)(askFirmware(TAG_CLOCK_RATE, CLOCK_CORE, 1) / 1000000),
		    (unsigned int)askFirmware(TAG_TEMPERATURE, 0, 1),
		    (unsigned int)askFirmware(TAG_THROTTLED, 0, 0));
	}
}

/*
 * The firmware starts the ARM at 700 MHz and leaves the rest to the system.
 * "Turbo" is the board's own full speed, 1000 MHz on a Pi Zero, and not
 * overclocking; the firmware still slows down by itself if it gets too hot.
 * The boot argument turbo=0 leaves things as they are.
 */
static void
setFullSpeed(void)
{
	uint32_t m[] = { 0, 0, TAG_SET_TURBO, 8, 8, 0, 1, 0 };
	uint32_t wanted = 1, seconds = 0, rate;

	(void)PE_parse_boot_argn("turbo", &wanted, sizeof(wanted));
	if (wanted && (pe_arm_mbox_call(m, sizeof(m)) != 0 ||
	    !(m[4] & TAG_ANSWERED)))
		IOLog("BCM2835PlatformExpert: the firmware has no turbo\n");
	rate = askFirmware(TAG_CLOCK_RATE, CLOCK_ARM, 1);
	if (rate != 0) {
		/* What sysctl's hw.cpufrequency says. */
		gPEClockFrequencyInfo.cpu_clock_rate_hz = rate;
		gPEClockFrequencyInfo.cpu_frequency_hz = rate;
	}
	IOLog("BCM2835PlatformExpert: ARM at %u MHz, core at %u MHz\n",
	    (unsigned int)(rate / 1000000),
	    (unsigned int)(askFirmware(TAG_CLOCK_RATE, CLOCK_CORE, 1) / 1000000));
	if (PE_parse_boot_argn("clocks", &seconds, sizeof(seconds)) && seconds)
		(void)IOCreateThread(watchClocks, (void *)(uintptr_t)seconds);
}

bool
BCM2835PlatformExpert::start(IOService *provider)
{
	if (!super::start(provider))
		return false;

	setFullSpeed();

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
