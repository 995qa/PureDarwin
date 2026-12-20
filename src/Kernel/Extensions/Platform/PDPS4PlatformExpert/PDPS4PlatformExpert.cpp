// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
#include "PDPS4PlatformExpert.h"
#include "PDPS4CPU.h"
#include "PDPS4NVRAM.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/platform/ApplePlatformExpert.h>
#include <kern/clock.h>
#include <mach/mach_time.h>

// The PS4 has no persistent wall clock until a southbridge RTC driver exists.
// Start at 2026-01-01T00:00:00Z and advance with mach_absolute_time so the
// calendar is monotonic for the life of the boot.
#define kPDPS4BootEpoch 1767225600L

extern "C" kern_return_t ml_processor_register(cpu_id_t cpu_id, uint32_t lapic_id,
    processor_t *processor_out, boolean_t boot_cpu, boolean_t start);

static uint32_t
pd_ps4_boot_lapic_id(void)
{
	uint32_t eax, ebx, ecx, edx;

	__asm__ volatile ("cpuid"
	    : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
	    : "a"(0), "c"(0));
	if (eax >= 0xb) {
		__asm__ volatile ("cpuid"
		    : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
		    : "a"(0xb), "c"(0));
		return edx;
	}
	__asm__ volatile ("cpuid"
	    : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
	    : "a"(1), "c"(0));
	return ebx >> 24;
}

// No ACPI or southbridge power controller is present on this image yet; stop
// the CPU cleanly on halt and restart requests and acknowledge the rest.
static int
pd_ps4_halt_restart(unsigned int type)
{
	switch (type) {
	case kPEHaltCPU:
	case kPERestartCPU:
	case kPEHangCPU:
	case kPEUPSDelayHaltCPU:
	case kPEPanicRestartCPU:
	case kPEPanicRestartCPUNoCallouts:
		for (;;) {
			__asm__ volatile ("cli; hlt" : : : "memory");
		}
	default:
		return 0;
	}
}

#define super IODTPlatformExpert
OSDefineMetaClassAndStructors(PDPS4PlatformExpert, IODTPlatformExpert);

IOService *
PDPS4PlatformExpert::probe(IOService *provider, SInt32 *score)
{
	IOService *result = super::probe(provider, score);
	if (result != NULL && score != NULL) {
		*score = 10000;
	}
	return result;
}

bool
PDPS4PlatformExpert::start(IOService *provider)
{
	setBootROMType(kBootROMTypeNewWorld);

	// configure() inside super::start() publishes /cpus and the top-level nubs
	if (!super::start(provider)) {
		return false;
	}
	PE_halt_restart = pd_ps4_halt_restart;
	registerService();

	if (!startCPUs()) {
		IOLog("PDPS4PlatformExpert: could not register the boot cpu\n");
		return false;
	}
	publishRTC();
	if (!startNVRAM()) {
		IOLog("PDPS4PlatformExpert: no usable NVRAM bank from the loader\n");
	}
	return true;
}

bool
PDPS4PlatformExpert::startCPUs(void)
{
	PDPS4CPU *cpu;
	processor_t proc = NULL;
	kern_return_t kr;
	uint32_t lapicId = pd_ps4_boot_lapic_id();

	cpu = new PDPS4CPU;
	if (cpu == NULL || !cpu->init()) {
		OSSafeReleaseNULL(cpu);
		return false;
	}
	if (!cpu->attach(this)) {
		cpu->release();
		return false;
	}
	if (!cpu->startBoot(this, 0)) {
		IOLog("PDPS4PlatformExpert: could not start the IOCPU\n");
		cpu->detach(this);
		cpu->release();
		return false;
	}

	// Register every CPU before starting any; the boot cpu is the only one the
	// single-CPU bring-up image describes.
	kr = ml_processor_register((cpu_id_t)cpu, lapicId, &proc, TRUE, FALSE);
	if (kr != KERN_SUCCESS) {
		IOLog("PDPS4PlatformExpert: registering LAPIC %u failed (0x%x)\n", lapicId, kr);
		cpu->detach(this);
		cpu->release();
		return false;
	}
	kr = ml_processor_register((cpu_id_t)cpu, lapicId, &proc, TRUE, TRUE);
	if (kr != KERN_SUCCESS) {
		IOLog("PDPS4PlatformExpert: starting LAPIC %u failed (0x%x)\n", lapicId, kr);
		cpu->detach(this);
		cpu->release();
		return false;
	}
	// The kernel keeps the cpu_id (PCI) pointer for later cpu calls; keep
	// our creation reference alive for the life of the boot, as AppleI386CPU does.
	return true;
}

bool
PDPS4PlatformExpert::startNVRAM(void)
{
	IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
	OSData *sizeData;
	OSData *bank;
	PDPS4NVRAM *nvram;
	UInt32 size;

	if (chosen == NULL) {
		return false;
	}
	sizeData = OSDynamicCast(OSData, chosen->getProperty("nvram-bank-size"));
	bank = OSDynamicCast(OSData, chosen->getProperty("nvram-proxy-data"));
	if (sizeData == NULL || sizeData->getLength() != sizeof(UInt32) || bank == NULL) {
		chosen->release();
		return false;
	}
	memcpy(&size, sizeData->getBytesNoCopy(), sizeof(size));
	if (size == 0 || bank->getLength() != size) {
		chosen->release();
		return false;
	}

	nvram = PDPS4NVRAM::withBank(bank->getBytesNoCopy(), size);
	chosen->release();
	if (nvram == NULL) {
		return false;
	}
	if (!nvram->attach(this) || !nvram->start(this)) {
		nvram->detach(this);
		nvram->release();
		return false;
	}
	// IONVRAMController::registerService installs the controller on /options
	// and makes IOPlatformExpert publish the IONVRAM resource and UUID.
	nvram->registerService();
	nvram->release();
	return true;
}

long
PDPS4PlatformExpert::rtcUptimeSeconds(void)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return (long)(ns / NSEC_PER_SEC);
}

// IOKitInitializeTime waits for IORTC and then calls getGMTTimeOfDay().
void
PDPS4PlatformExpert::publishRTC(void)
{
	fRTCBase = kPDPS4BootEpoch - rtcUptimeSeconds();
	fRTCBaseSet = true;
	publishResource("IORTC", this);
}

long
PDPS4PlatformExpert::getGMTTimeOfDay(void)
{
	long up = rtcUptimeSeconds();
	if (!fRTCBaseSet) {
		fRTCBase = kPDPS4BootEpoch - up;
		fRTCBaseSet = true;
	}
	return fRTCBase + up;
}

void
PDPS4PlatformExpert::setGMTTimeOfDay(long secs)
{
	fRTCBase = secs - rtcUptimeSeconds();
	fRTCBaseSet = true;
}

const char *
PDPS4PlatformExpert::deleteList(void)
{
	return "('pd-delete-none')";
}

const char *
PDPS4PlatformExpert::excludeList(void)
{
	return NULL;
}

bool
PDPS4PlatformExpert::getMachineName(char *name, int maxLength)
{
	if (name == NULL || maxLength <= 0) {
		return false;
	}
	strlcpy(name, "x86_64", (size_t)maxLength);
	return true;
}

bool
PDPS4PlatformExpert::getModelName(char *name, int maxLength)
{
	if (name == NULL || maxLength <= 0) {
		return false;
	}
	strlcpy(name, "PlayStation 4", (size_t)maxLength);
	return true;
}
