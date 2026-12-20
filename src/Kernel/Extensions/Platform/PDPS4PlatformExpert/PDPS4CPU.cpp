// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
#include "PDPS4CPU.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <i386/machine_routines.h>

extern "C" void lapic_end_of_interrupt(void);

static PDPS4CPUInterruptController *gPDPS4CPUIC;

#undef super
#define super IOCPU

OSDefineMetaClassAndStructors(PDPS4CPU, IOCPU);

IOService *
PDPS4CPU::probe(IOService *provider, SInt32 *score)
{
	(void)provider;
	(void)score;
	return this;
}

void
PDPS4CPU::free(void)
{
	OSSafeReleaseNULL(fName);
	super::free();
}

bool
PDPS4CPU::startBoot(IOService *provider, UInt32 cpuNumber)
{
	if (!start(provider)) {
		return false;
	}
	setCPUNumber(cpuNumber);
	setCPUState(kIOCPUStateUninitalized);
	if (fName == NULL) {
		fName = OSSymbol::withCString("Primary0");
	}

	if (gPDPS4CPUIC == NULL) {
		gPDPS4CPUIC = new PDPS4CPUInterruptController;
		if (gPDPS4CPUIC == NULL) {
			return false;
		}
		if (gPDPS4CPUIC->initCPUInterruptController(1, 1) != kIOReturnSuccess) {
			OSSafeReleaseNULL(gPDPS4CPUIC);
			return false;
		}
		// One controller for the machine; attaching to the cpu keeps it in the
		// platform expert provider chain.
		gPDPS4CPUIC->attach(this);
		gPDPS4CPUIC->registerCPUInterruptController();
	}

	initCPU(true);
	registerService();
	return true;
}

// Runs on this cpu from the kernel while interrupts are masked. The boot cpu
// reaches it once from startBoot() and again through PE_cpu_machine_init()
// from processor_boot(); enabling the interrupt twice would leave the
// controller waiting for a cpu that never arrives.
void
PDPS4CPU::initCPU(bool boot)
{
	(void)boot;
	if (gPDPS4CPUIC != NULL && !fInterruptEnabled) {
		gPDPS4CPUIC->enableCPUInterrupt(this);
		fInterruptEnabled = true;
	}
	setCPUState(kIOCPUStateRunning);
}

void
PDPS4CPU::quiesceCPU(void)
{
}

kern_return_t
PDPS4CPU::startCPU(vm_offset_t start_paddr, vm_offset_t arg_paddr)
{
	(void)start_paddr;
	(void)arg_paddr;
	return KERN_FAILURE;
}

void
PDPS4CPU::haltCPU(void)
{
}

const OSSymbol *
PDPS4CPU::getCPUName(void)
{
	if (fName == NULL) {
		fName = OSSymbol::withCString("Primary0");
	}
	return fName;
}

#undef super
#define super IOCPUInterruptController

OSDefineMetaClassAndStructors(PDPS4CPUInterruptController, IOCPUInterruptController);

// x86 delivers device interrupts through PE_incoming_interrupt(), which reaches
// this handler through the installed PE interrupt handler. The incoming source
// is the interrupt vector; the primary handler registered on vector zero (the
// IO-APIC chain, when one is present) decodes it. As in the Apple x86 CPU
// controller, an unregistered vector is acknowledged here and a registered one
// owns its own EOI.
IOReturn
PDPS4CPUInterruptController::handleInterrupt(void *refCon, IOService *nub, int source)
{
	IOInterruptVector *vector = &vectors[0];

	(void)nub;
	if (!vector->interruptRegistered) {
		lapic_end_of_interrupt();
		return kIOReturnInvalid;
	}
	vector->handler(vector->target, refCon, vector->nub, source);
	return kIOReturnSuccess;
}
