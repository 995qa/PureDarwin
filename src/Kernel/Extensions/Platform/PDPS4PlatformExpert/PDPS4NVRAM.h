// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause

#ifndef _PDPS4NVRAM_H
#define _PDPS4NVRAM_H

#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/nvram/IONVRAMController.h>

// RAM copy of the single CHRP bank the loader handed over in /chosen.
// Changes last for the current boot; the root image is read-only in RAM anyway.
class PDPS4NVRAM : public IONVRAMController
{
	OSDeclareDefaultStructors(PDPS4NVRAM)

private:
	UInt8 *fImage = NULL;
	UInt32 fSize = 0;

public:
	static PDPS4NVRAM *withBank(const void *blank, UInt32 size);
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn read(IOByteCount offset, UInt8 *buffer, IOByteCount length) APPLE_KEXT_OVERRIDE;
	virtual IOReturn write(IOByteCount offset, UInt8 *buffer, IOByteCount length) APPLE_KEXT_OVERRIDE;
	virtual IOReturn select(uint32_t bank) APPLE_KEXT_OVERRIDE;
	virtual IOReturn eraseBank(void) APPLE_KEXT_OVERRIDE;
};

#endif /* _PDPS4NVRAM_H */
