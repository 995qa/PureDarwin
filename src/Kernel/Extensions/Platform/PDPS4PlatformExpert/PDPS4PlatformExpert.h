// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause

#ifndef _PDPS4PLATFORMEXPERT_H
#define _PDPS4PLATFORMEXPERT_H

#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceTreeSupport.h>

class PDPS4PlatformExpert : public IODTPlatformExpert
{
	OSDeclareDefaultStructors(PDPS4PlatformExpert)

private:
	long fRTCBase = 0;
	bool fRTCBaseSet = false;

	bool startCPUs(void);
	bool startNVRAM(void);
	void publishRTC(void);
	long rtcUptimeSeconds(void);

public:
	virtual IOService *probe(IOService *provider, SInt32 *score) APPLE_KEXT_OVERRIDE;
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual const char *deleteList(void) APPLE_KEXT_OVERRIDE;
	virtual const char *excludeList(void) APPLE_KEXT_OVERRIDE;
	virtual bool getMachineName(char *name, int maxLength) APPLE_KEXT_OVERRIDE;
	virtual bool getModelName(char *name, int maxLength) APPLE_KEXT_OVERRIDE;
	virtual long getGMTTimeOfDay(void) APPLE_KEXT_OVERRIDE;
	virtual void setGMTTimeOfDay(long secs) APPLE_KEXT_OVERRIDE;
};

#endif /* _PDPS4PLATFORMEXPERT_H */
