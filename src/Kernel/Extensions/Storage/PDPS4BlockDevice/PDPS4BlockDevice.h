// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause

#ifndef _PDPS4BLOCKDEVICE_H
#define _PDPS4BLOCKDEVICE_H

#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/storage/IOBlockStorageDevice.h>

// Root image exposed as a 512-byte-sector block device. The loader keeps the
// image in RAM and publishes one physical page number per 512-byte sector in
// the DT node that drives this driver.
class PDPS4BlockDevice : public IOBlockStorageDevice
{
	OSDeclareDefaultStructors(PDPS4BlockDevice)

private:
	IOLock *fLock = NULL;
	UInt8 *fBounce = NULL;
	UInt64 fPfnTable = 0;
	UInt64 fPfnCount = 0;
	UInt64 fBlockCount = 0;
	UInt64 fDiskSize = 0;
	UInt32 fBlockSize = 0;

	bool mapPfn(UInt64 sector, UInt64 *pfn);
	bool copyBytes(UInt64 offset, UInt8 *buffer, IOByteCount bytes, bool write);

public:
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void stop(IOService *provider) APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;

	virtual IOReturn doEjectMedia(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn doFormatMedia(UInt64 byteCapacity) APPLE_KEXT_OVERRIDE;
	virtual UInt32 doGetFormatCapacities(UInt64 *capacities, UInt32 capacitiesMaxCount) const APPLE_KEXT_OVERRIDE;
	virtual char *getVendorString(void) APPLE_KEXT_OVERRIDE;
	virtual char *getProductString(void) APPLE_KEXT_OVERRIDE;
	virtual char *getRevisionString(void) APPLE_KEXT_OVERRIDE;
	virtual char *getAdditionalDeviceInfoString(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn reportBlockSize(UInt64 *blockSize) APPLE_KEXT_OVERRIDE;
	virtual IOReturn reportEjectability(bool *isEjectable) APPLE_KEXT_OVERRIDE;
	virtual IOReturn reportMaxValidBlock(UInt64 *maxBlock) APPLE_KEXT_OVERRIDE;
	virtual IOReturn reportMediaState(bool *mediaPresent, bool *changedState = 0) APPLE_KEXT_OVERRIDE;
	virtual IOReturn reportRemovability(bool *isRemovable) APPLE_KEXT_OVERRIDE;
	virtual IOReturn reportWriteProtection(bool *isWriteProtected) APPLE_KEXT_OVERRIDE;
	virtual IOReturn getWriteCacheState(bool *enabled) APPLE_KEXT_OVERRIDE;
	virtual IOReturn setWriteCacheState(bool enabled) APPLE_KEXT_OVERRIDE;
	virtual IOReturn doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 nblks,
	    IOStorageAttributes *attributes, IOStorageCompletion *completion) APPLE_KEXT_OVERRIDE;
	virtual IOReturn doSynchronizeCache(void) APPLE_KEXT_OVERRIDE;
};

#endif /* _PDPS4BLOCKDEVICE_H */
