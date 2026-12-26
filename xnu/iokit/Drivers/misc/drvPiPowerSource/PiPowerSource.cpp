/*
 * PiZXNU: the battery iOS wants to have.
 *
 * The Pi has none and always runs from its supply. iOS's SpringBoard and
 * configd look for an IOPMPowerSource, and without one show an empty
 * battery. So there is one here: full, with the supply connected.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#include <IOKit/IOLib.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>

class PiPowerSource : public IOPMPowerSource {
	OSDeclareDefaultStructors(PiPowerSource)

public:
	virtual bool	init(OSDictionary *personality);
	virtual bool	start(IOService *provider);
};

#define super IOPMPowerSource
OSDefineMetaClassAndStructors(PiPowerSource, IOPMPowerSource)

/* The base class only has an init() without the driver's personality. */
bool
PiPowerSource::init(OSDictionary *personality)
{
	return super::init() && (personality == NULL ||
	    getPropertyTable()->merge(personality));
}

bool
PiPowerSource::start(IOService *provider)
{
	if (!super::start(provider))
		return false;
	setExternalConnected(true);
	setExternalChargeCapable(true);
	setBatteryInstalled(true);
	setIsCharging(false);
	setAtWarnLevel(false);
	setAtCriticalLevel(false);
	setCurrentCapacity(100);
	setMaxCapacity(100);
	setProperty("FullyCharged", true);	/* iOS's own */
	setProperty("DesignCapacity", 100ULL, 32);
	updateStatus();
	registerService();
	return true;
}
