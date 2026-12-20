/* Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause */
#include "PDPS4Framebuffer.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/graphics/PDDisplayModes.h>
#include <pexpert/pexpert.h>

#define kPDPS4ModeID 1
#define kPDPS4Depth  0

#define super IOFramebuffer
OSDefineMetaClassAndStructors(PDPS4Framebuffer, IOFramebuffer)

bool
PDPS4Framebuffer::start(IOService *provider)
{
	PE_Video video;
	IOPlatformExpert *pe;
	UInt64 base, pitch;

	if (provider == NULL)
		return false;
	pe = getPlatform();
	if (pe == NULL || pe->getConsoleInfo(&video) != kIOReturnSuccess)
		return false;

	base = ((UInt64)video.v_baseAddr) & ~3ULL;
	pitch = ((UInt64)video.v_rowBytes) & 0x7fffffffULL;
	if (base == 0 || video.v_depth != 32 || video.v_width == 0 || video.v_height == 0)
		return false;
	if (video.v_width > 8192 || video.v_height > 8192)
		return false;
	if (pitch < (UInt64)video.v_width * 4 || pitch > 0x1000000ULL)
		return false;
	if ((UInt64)video.v_height > 0x100000000ULL / pitch)
		return false;

	fBase = (IOPhysicalAddress)base;
	fPitch = (UInt32)pitch;
	fWidth = (UInt32)video.v_width;
	fHeight = (UInt32)video.v_height;
	fSize = (IOByteCount)(pitch * (UInt64)video.v_height);

	if (!super::start(provider))
		return false;
	PDDisplayModesPublish(this);
	return true;
}

IOReturn
PDPS4Framebuffer::enableController(void)
{
	return kIOReturnSuccess;
}

const char *
PDPS4Framebuffer::getPixelFormats(void)
{
	return IO32BitDirectPixels;
}

IOItemCount
PDPS4Framebuffer::getDisplayModeCount(void)
{
	return 1;
}

IOReturn
PDPS4Framebuffer::getDisplayModes(IODisplayModeID *allDisplayModes)
{
	if (allDisplayModes == NULL)
		return kIOReturnBadArgument;
	allDisplayModes[0] = kPDPS4ModeID;
	return kIOReturnSuccess;
}

IOReturn
PDPS4Framebuffer::getInformationForDisplayMode(IODisplayModeID displayMode,
    IODisplayModeInformation *info)
{
	if (displayMode != kPDPS4ModeID || info == NULL)
		return kIOReturnUnsupportedMode;
	bzero(info, sizeof(*info));
	info->nominalWidth = fWidth;
	info->nominalHeight = fHeight;
	info->refreshRate = 60 << 16;
	info->maxDepthIndex = kPDPS4Depth;
	return kIOReturnSuccess;
}

UInt64
PDPS4Framebuffer::getPixelFormatsForDisplayMode(IODisplayModeID displayMode,
    IOIndex depth)
{
	(void)displayMode;
	(void)depth;
	return 0;
}

IOReturn
PDPS4Framebuffer::getPixelInformation(IODisplayModeID displayMode, IOIndex depth,
    IOPixelAperture aperture, IOPixelInformation *pixelInfo)
{
	if (displayMode != kPDPS4ModeID || depth != kPDPS4Depth ||
	    aperture != kIOFBSystemAperture || pixelInfo == NULL)
		return kIOReturnUnsupportedMode;
	bzero(pixelInfo, sizeof(*pixelInfo));
	pixelInfo->activeWidth = fWidth;
	pixelInfo->activeHeight = fHeight;
	pixelInfo->bytesPerRow = fPitch;
	strlcpy(pixelInfo->pixelFormat, IO32BitDirectPixels,
	    sizeof(pixelInfo->pixelFormat));
	pixelInfo->pixelType = kIORGBDirectPixels;
	pixelInfo->componentMasks[0] = 0x00ff0000;
	pixelInfo->componentMasks[1] = 0x0000ff00;
	pixelInfo->componentMasks[2] = 0x000000ff;
	pixelInfo->bitsPerPixel = 32;
	pixelInfo->componentCount = 3;
	pixelInfo->bitsPerComponent = 8;
	return kIOReturnSuccess;
}

IOReturn
PDPS4Framebuffer::getCurrentDisplayMode(IODisplayModeID *displayMode,
    IOIndex *depth)
{
	if (displayMode != NULL)
		*displayMode = kPDPS4ModeID;
	if (depth != NULL)
		*depth = kPDPS4Depth;
	return kIOReturnSuccess;
}

IOReturn
PDPS4Framebuffer::setDisplayMode(IODisplayModeID displayMode, IOIndex depth)
{
	if (displayMode != kPDPS4ModeID || depth != kPDPS4Depth)
		return kIOReturnUnsupportedMode;
	return kIOReturnSuccess;
}

IODeviceMemory *
PDPS4Framebuffer::getApertureRange(IOPixelAperture aperture)
{
	if (aperture != kIOFBSystemAperture)
		return NULL;
	return IODeviceMemory::withRange(fBase, fSize);
}

IODeviceMemory *
PDPS4Framebuffer::getVRAMRange(void)
{
	return getApertureRange(kIOFBSystemAperture);
}

bool
PDPS4Framebuffer::isConsoleDevice(void)
{
	return true;
}

IOReturn
PDPS4Framebuffer::setCLUTWithEntries(IOColorEntry *colors, UInt32 index,
    UInt32 numEntries, IOOptionBits options)
{
	(void)colors;
	(void)index;
	(void)numEntries;
	(void)options;
	return kIOReturnSuccess;
}

IOReturn
PDPS4Framebuffer::setGammaTable(UInt32 channelCount, UInt32 dataCount,
    UInt32 dataWidth, void *data)
{
	(void)channelCount;
	(void)dataCount;
	(void)dataWidth;
	(void)data;
	return kIOReturnSuccess;
}
