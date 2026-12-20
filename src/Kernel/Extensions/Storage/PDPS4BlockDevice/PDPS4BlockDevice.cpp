// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
#include "PDPS4BlockDevice.h"

#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/storage/IOStorageProtocolCharacteristics.h>
#include <IOKit/IOKitKeys.h>

extern "C" int apply_func_phys(addr64_t src64, vm_size_t bytes,
    int (*func)(void *buffer, vm_size_t bytes, void *arg), void *arg);

#define kPDPS4SectorSize  512
#define kPDPS4PageSize    4096
#define kPDPS4MaxTransfer (1024 * 1024)

struct pd_copy_ctx {
	UInt8 *buffer;
	bool write;
};

// apply_func_phys() runs this callback with a direct kernel mapping of one
// short physical range. The loader PFN table gives one physical page per
// sector, so transfers never cross a page.
static int
pd_copy_page(void *mapped, vm_size_t bytes, void *arg)
{
	struct pd_copy_ctx *ctx = (struct pd_copy_ctx *)arg;

	if (ctx->write) {
		bcopy(ctx->buffer, mapped, bytes);
	} else {
		bcopy(mapped, ctx->buffer, bytes);
	}
	ctx->buffer += bytes;
	return 0;
}

static bool
pd_get_property(IORegistryEntry *entry, const char *key, UInt64 *value)
{
	OSData *data = OSDynamicCast(OSData, entry->getProperty(key));

	if (data == NULL) {
		return false;
	}
	if (data->getLength() == sizeof(UInt64)) {
		bcopy(data->getBytesNoCopy(), value, sizeof(UInt64));
		return true;
	}
	if (data->getLength() == sizeof(UInt32)) {
		UInt32 v;
		bcopy(data->getBytesNoCopy(), &v, sizeof(UInt32));
		*value = v;
		return true;
	}
	return false;
}

#define super IOBlockStorageDevice
OSDefineMetaClassAndStructors(PDPS4BlockDevice, IOBlockStorageDevice);

bool
PDPS4BlockDevice::mapPfn(UInt64 sector, UInt64 *pfn)
{
	UInt64 entryOffset;
	UInt64 entry = 0;
	struct pd_copy_ctx ctx;

	if (sector >= fPfnCount) {
		return false;
	}
	entryOffset = fPfnTable + sector * sizeof(UInt64);
	ctx.buffer = (UInt8 *)&entry;
	ctx.write = false;
	if (apply_func_phys(entryOffset, sizeof(UInt64), pd_copy_page, &ctx) != 0) {
		return false;
	}
	*pfn = entry;
	return true;
}

bool
PDPS4BlockDevice::copyBytes(UInt64 offset, UInt8 *buffer, IOByteCount bytes, bool write)
{
	struct pd_copy_ctx ctx;

	ctx.buffer = buffer;
	ctx.write = write;
	while (bytes > 0) {
		UInt64 sector = offset >> 9;
		UInt32 inSector = (UInt32)(offset & (kPDPS4SectorSize - 1));
		UInt64 pageOffset = offset & (kPDPS4PageSize - 1);
		UInt64 pfn = 0;
		UInt64 phys;
		IOByteCount chunk;

		if (!mapPfn(sector, &pfn)) {
			return false;
		}
		chunk = kPDPS4SectorSize - inSector;
		if (chunk > bytes) {
			chunk = bytes;
		}
		// The loader stores one PFN per sector, all eight sectors of a
		// 4KB image page sharing that page's PFN.
		phys = (pfn << 12) + pageOffset;
		if (apply_func_phys(phys, (vm_size_t)chunk, pd_copy_page, &ctx) != 0) {
			return false;
		}
		offset += chunk;
		bytes -= chunk;
	}
	return true;
}

bool
PDPS4BlockDevice::start(IOService *provider)
{
	OSDictionary *protocol;
	OSString *location;
	UInt64 value;

	if (!super::start(provider) || provider == NULL) {
		return false;
	}
	if (!pd_get_property(provider, "pfn-table", &fPfnTable)
	    || !pd_get_property(provider, "disk-size", &fDiskSize)
	    || !pd_get_property(provider, "pfn-count", &fPfnCount)) {
		return false;
	}
	fBlockSize = kPDPS4SectorSize;
	if (pd_get_property(provider, "block-size", &value)) {
		if (value != kPDPS4SectorSize) {
			return false;
		}
		fBlockSize = (UInt32)value;
	}
	if (fDiskSize < fBlockSize) {
		return false;
	}
	fBlockCount = fDiskSize / fBlockSize;
	if (fBlockCount == 0 || fPfnCount < fBlockCount) {
		return false;
	}

	fLock = IOLockAlloc();
	fBounce = (UInt8 *)IOMalloc(kPDPS4PageSize);
	if (fLock == NULL || fBounce == NULL) {
		return false;
	}

	protocol = OSDictionary::withCapacity(1);
	location = OSString::withCString(kIOPropertyInternalKey);
	if (protocol == NULL || location == NULL) {
		OSSafeReleaseNULL(location);
		OSSafeReleaseNULL(protocol);
		return false;
	}
	protocol->setObject(kIOPropertyPhysicalInterconnectLocationKey, location);
	setProperty(kIOPropertyProtocolCharacteristicsKey, protocol);
	location->release();
	protocol->release();

	setProperty(kIOBlockStorageDeviceTypeKey, kIOBlockStorageDeviceTypeGeneric);
	setProperty(kIOMaximumByteCountReadKey, (UInt64)kPDPS4MaxTransfer, 64);
	setProperty(kIOMaximumByteCountWriteKey, (UInt64)kPDPS4MaxTransfer, 64);
	setProperty(kIOMaximumBlockCountReadKey, (UInt64)(kPDPS4MaxTransfer / kPDPS4SectorSize), 64);
	setProperty(kIOMaximumBlockCountWriteKey, (UInt64)(kPDPS4MaxTransfer / kPDPS4SectorSize), 64);
	setProperty(kIOMinimumSegmentAlignmentByteCountKey, (UInt64)kPDPS4SectorSize, 64);

	registerService();
	return true;
}

void
PDPS4BlockDevice::stop(IOService *provider)
{
	super::stop(provider);
}

void
PDPS4BlockDevice::free(void)
{
	if (fBounce != NULL) {
		IOFree(fBounce, kPDPS4PageSize);
		fBounce = NULL;
	}
	if (fLock != NULL) {
		IOLockFree(fLock);
		fLock = NULL;
	}
	super::free();
}

IOReturn
PDPS4BlockDevice::doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 nblks,
    IOStorageAttributes *attributes, IOStorageCompletion *completion)
{
	IOByteCount bytes;
	IOByteCount done = 0;
	UInt64 offset;
	bool write;
	bool ok = true;

	(void)attributes;
	if (buffer == NULL || completion == NULL) {
		return kIOReturnBadArgument;
	}
	if (block > fBlockCount || nblks > fBlockCount - block) {
		return kIOReturnBadArgument;
	}
	if (nblks == 0) {
		IOStorage::complete(completion, kIOReturnSuccess, 0);
		return kIOReturnSuccess;
	}
	bytes = (IOByteCount)nblks * fBlockSize;
	offset = block * fBlockSize;
	write = (buffer->getDirection() & kIODirectionOut) != 0;
	if (buffer->prepare() != kIOReturnSuccess) {
		return kIOReturnVMError;
	}

	IOLockLock(fLock);
	while (done < bytes) {
		IOByteCount chunk = bytes - done;
		if (chunk > kPDPS4SectorSize) {
			chunk = kPDPS4SectorSize;
		}
		if (write) {
			if (buffer->readBytes(done, fBounce, chunk) != chunk) {
				ok = false;
				break;
			}
		} else if (!copyBytes(offset + done, fBounce, chunk, false)) {
			ok = false;
			break;
		}
		if (write && !copyBytes(offset + done, fBounce, chunk, true)) {
			ok = false;
			break;
		}
		if (!write && buffer->writeBytes(done, fBounce, chunk) != chunk) {
			ok = false;
			break;
		}
		done += chunk;
	}
	IOLockUnlock(fLock);

	buffer->complete();
	IOStorage::complete(completion, ok ? kIOReturnSuccess : kIOReturnIOError,
	    ok ? bytes : 0);
	return kIOReturnSuccess;
}

IOReturn
PDPS4BlockDevice::doEjectMedia(void)
{
	return kIOReturnUnsupported;
}

IOReturn
PDPS4BlockDevice::doFormatMedia(UInt64 byteCapacity)
{
	(void)byteCapacity;
	return kIOReturnUnsupported;
}

UInt32
PDPS4BlockDevice::doGetFormatCapacities(UInt64 *capacities, UInt32 capacitiesMaxCount) const
{
	if (capacities != NULL && capacitiesMaxCount >= 1) {
		capacities[0] = fDiskSize;
	}
	return 1;
}

char *
PDPS4BlockDevice::getVendorString(void)
{
	return (char *)"PureDarwin";
}

char *
PDPS4BlockDevice::getProductString(void)
{
	return (char *)"PS4 root image";
}

char *
PDPS4BlockDevice::getRevisionString(void)
{
	return (char *)"1.0";
}

char *
PDPS4BlockDevice::getAdditionalDeviceInfoString(void)
{
	return (char *)"RAM-backed root image";
}

IOReturn
PDPS4BlockDevice::reportBlockSize(UInt64 *blockSize)
{
	if (blockSize == NULL) {
		return kIOReturnBadArgument;
	}
	*blockSize = fBlockSize;
	return kIOReturnSuccess;
}

IOReturn
PDPS4BlockDevice::reportEjectability(bool *isEjectable)
{
	if (isEjectable == NULL) {
		return kIOReturnBadArgument;
	}
	*isEjectable = false;
	return kIOReturnSuccess;
}

IOReturn
PDPS4BlockDevice::reportMaxValidBlock(UInt64 *maxBlock)
{
	if (maxBlock == NULL) {
		return kIOReturnBadArgument;
	}
	*maxBlock = fBlockCount - 1;
	return kIOReturnSuccess;
}

IOReturn
PDPS4BlockDevice::reportMediaState(bool *mediaPresent, bool *changedState)
{
	if (mediaPresent == NULL) {
		return kIOReturnBadArgument;
	}
	*mediaPresent = true;
	if (changedState != NULL) {
		*changedState = false;
	}
	return kIOReturnSuccess;
}

IOReturn
PDPS4BlockDevice::reportRemovability(bool *isRemovable)
{
	if (isRemovable == NULL) {
		return kIOReturnBadArgument;
	}
	*isRemovable = false;
	return kIOReturnSuccess;
}

IOReturn
PDPS4BlockDevice::reportWriteProtection(bool *isWriteProtected)
{
	if (isWriteProtected == NULL) {
		return kIOReturnBadArgument;
	}
	*isWriteProtected = false;
	return kIOReturnSuccess;
}

IOReturn
PDPS4BlockDevice::getWriteCacheState(bool *enabled)
{
	if (enabled == NULL) {
		return kIOReturnBadArgument;
	}
	*enabled = false;
	return kIOReturnSuccess;
}

IOReturn
PDPS4BlockDevice::setWriteCacheState(bool enabled)
{
	(void)enabled;
	return kIOReturnUnsupported;
}

IOReturn
PDPS4BlockDevice::doSynchronizeCache(void)
{
	return kIOReturnSuccess;
}
