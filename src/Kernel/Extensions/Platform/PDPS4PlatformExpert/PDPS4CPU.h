// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause

#ifndef _PDPS4CPU_H
#define _PDPS4CPU_H

#include <IOKit/IOCPU.h>

// One logical x86 CPU for the single-CPU PS4 bring-up image.
// x86 XNU registers processors through ml_processor_register() rather than
// matching an IOCPU nub, so the platform expert creates this object directly.
class PDPS4CPU : public IOCPU
{
	OSDeclareDefaultStructors(PDPS4CPU)

private:
	const OSSymbol *fName = NULL;
	bool fInterruptEnabled = false;

public:
	virtual IOService *probe(IOService *provider, SInt32 *score) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual void initCPU(bool boot) APPLE_KEXT_OVERRIDE;
	virtual void quiesceCPU(void) APPLE_KEXT_OVERRIDE;
	virtual kern_return_t startCPU(vm_offset_t start_paddr, vm_offset_t arg_paddr) APPLE_KEXT_OVERRIDE;
	virtual void haltCPU(void) APPLE_KEXT_OVERRIDE;
	virtual const OSSymbol *getCPUName(void) APPLE_KEXT_OVERRIDE;

	// Attach to the platform, create the shared CPU interrupt controller and
	// enter the running state before ml_processor_register() starts it.
	bool startBoot(IOService *provider, UInt32 cpuNumber);
};

class PDPS4CPUInterruptController : public IOCPUInterruptController
{
	OSDeclareDefaultStructors(PDPS4CPUInterruptController)

public:
	virtual IOReturn handleInterrupt(void *refCon, IOService *nub, int source) APPLE_KEXT_OVERRIDE;
};

#endif /* _PDPS4CPU_H */
