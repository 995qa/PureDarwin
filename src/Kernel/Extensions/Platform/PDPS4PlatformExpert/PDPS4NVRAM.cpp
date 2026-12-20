// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
#include "PDPS4NVRAM.h"

#define super IONVRAMController
OSDefineMetaClassAndStructors(PDPS4NVRAM, IONVRAMController);

PDPS4NVRAM *
PDPS4NVRAM::withBank(const void *blank, UInt32 size)
{
	PDPS4NVRAM *nvram;

	if (blank == NULL || size == 0) {
		return NULL;
	}
	nvram = new PDPS4NVRAM;
	if (nvram == NULL || !nvram->init()) {
		OSSafeReleaseNULL(nvram);
		return NULL;
	}
	nvram->fImage = (UInt8 *)IOMalloc(size);
	if (nvram->fImage == NULL) {
		nvram->release();
		return NULL;
	}
	nvram->fSize = size;
	bcopy(blank, nvram->fImage, size);
	return nvram;
}

void
PDPS4NVRAM::free(void)
{
	if (fImage != NULL) {
		IOFree(fImage, fSize);
		fImage = NULL;
	}
	fSize = 0;
	super::free();
}

IOReturn
PDPS4NVRAM::read(IOByteCount offset, UInt8 *buffer, IOByteCount length)
{
	if (fImage == NULL || buffer == NULL || offset > fSize || length > fSize - offset) {
		return kIOReturnBadArgument;
	}
	bcopy(fImage + offset, buffer, length);
	return kIOReturnSuccess;
}

IOReturn
PDPS4NVRAM::write(IOByteCount offset, UInt8 *buffer, IOByteCount length)
{
	if (fImage == NULL || buffer == NULL || offset > fSize || length > fSize - offset) {
		return kIOReturnBadArgument;
	}
	bcopy(buffer, fImage + offset, length);
	return kIOReturnSuccess;
}

IOReturn
PDPS4NVRAM::select(uint32_t bank)
{
	return bank == 0 ? kIOReturnSuccess : kIOReturnBadArgument;
}

IOReturn
PDPS4NVRAM::eraseBank(void)
{
	if (fImage != NULL) {
		bzero(fImage, fSize);
	}
	return kIOReturnSuccess;
}
