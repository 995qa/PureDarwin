/* Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause */
#ifndef _PD_PS4_FRAMEBUFFER_H
#define _PD_PS4_FRAMEBUFFER_H

#include <IOKit/graphics/IOFramebuffer.h>

class PDPS4Framebuffer : public IOFramebuffer
{
	OSDeclareDefaultStructors(PDPS4Framebuffer);

private:
	IOPhysicalAddress fBase;
	IOByteCount fSize;
	UInt32 fWidth;
	UInt32 fHeight;
	UInt32 fPitch;

public:
	bool start(IOService *provider) APPLE_KEXT_OVERRIDE;

	IOReturn enableController(void) APPLE_KEXT_OVERRIDE;
	const char *getPixelFormats(void) APPLE_KEXT_OVERRIDE;
	IOItemCount getDisplayModeCount(void) APPLE_KEXT_OVERRIDE;
	IOReturn getDisplayModes(IODisplayModeID *allDisplayModes) APPLE_KEXT_OVERRIDE;
	IOReturn getInformationForDisplayMode(IODisplayModeID displayMode,
	    IODisplayModeInformation *info) APPLE_KEXT_OVERRIDE;
	UInt64 getPixelFormatsForDisplayMode(IODisplayModeID displayMode,
	    IOIndex depth) APPLE_KEXT_OVERRIDE;
	IOReturn getPixelInformation(IODisplayModeID displayMode, IOIndex depth,
	    IOPixelAperture aperture, IOPixelInformation *pixelInfo) APPLE_KEXT_OVERRIDE;
	IOReturn getCurrentDisplayMode(IODisplayModeID *displayMode,
	    IOIndex *depth) APPLE_KEXT_OVERRIDE;
	IOReturn setDisplayMode(IODisplayModeID displayMode,
	    IOIndex depth) APPLE_KEXT_OVERRIDE;
	IODeviceMemory *getApertureRange(IOPixelAperture aperture) APPLE_KEXT_OVERRIDE;
	IODeviceMemory *getVRAMRange(void) APPLE_KEXT_OVERRIDE;
	bool isConsoleDevice(void) APPLE_KEXT_OVERRIDE;
	IOReturn setCLUTWithEntries(IOColorEntry *colors, UInt32 index,
	    UInt32 numEntries, IOOptionBits options) APPLE_KEXT_OVERRIDE;
	IOReturn setGammaTable(UInt32 channelCount, UInt32 dataCount,
	    UInt32 dataWidth, void *data) APPLE_KEXT_OVERRIDE;
};

#endif
