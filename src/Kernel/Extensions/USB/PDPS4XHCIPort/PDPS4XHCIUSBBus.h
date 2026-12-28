// PDPS4XHCIUSBBus.h - IOUSBController over PDPS4XHCIPort for USB devices the port does not handle itself
// Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MIT
// bulk, interrupt IN and isochronous endpoints get a ring each (no interrupt OUT), USBDeviceAddress is the slot ID
// PDPS4XHCIUSBBus: IOUSBController over PDPS4XHCIPort's slot primitives for devices it doesn't special-case.
// bulk and interrupt IN endpoints get a ring each (no isoc or interrupt OUT), USBDeviceAddress is the slot ID

#ifndef _PDPS4_XHCI_USB_BUS_H
#define _PDPS4_XHCI_USB_BUS_H

#include <IOKit/usb/IOUSBController.h>

class PDPS4XHCIPort;

class PDPS4XHCIUSBBus : public IOUSBController
{
    OSDeclareDefaultStructors(PDPS4XHCIUSBBus)

public:
    bool initWithPort(PDPS4XHCIPort *port);

    virtual IOReturn UIMOpenPipe(USBDeviceAddress address, UInt8 speed, Endpoint *endpoint) APPLE_KEXT_OVERRIDE;
    virtual IOReturn UIMClosePipe(USBDeviceAddress address, Endpoint *endpoint) APPLE_KEXT_OVERRIDE;
    virtual IOReturn UIMAbortPipe(USBDeviceAddress address, Endpoint *endpoint) APPLE_KEXT_OVERRIDE;
    virtual IOReturn UIMClearPipeStall(USBDeviceAddress address, Endpoint *endpoint) APPLE_KEXT_OVERRIDE;

    virtual IOReturn UIMDeviceRequest(IOUSBDevRequest *request, USBDeviceAddress address) APPLE_KEXT_OVERRIDE;

    virtual IOReturn Read(IOMemoryDescriptor *buffer, USBDeviceAddress address,
                          Endpoint *endpoint, IOUSBCompletion *completion = 0) APPLE_KEXT_OVERRIDE;
    virtual IOReturn Read(IOMemoryDescriptor *buffer, USBDeviceAddress address,
                          Endpoint *endpoint, IOUSBCompletion *completion,
                          UInt32 noDataTimeout, UInt32 completionTimeout,
                          IOByteCount reqCount) APPLE_KEXT_OVERRIDE;

    virtual IOReturn Write(IOMemoryDescriptor *buffer, USBDeviceAddress address,
                           Endpoint *endpoint, IOUSBCompletion *completion = 0) APPLE_KEXT_OVERRIDE;
    virtual IOReturn Write(IOMemoryDescriptor *buffer, USBDeviceAddress address,
                           Endpoint *endpoint, IOUSBCompletion *completion,
                           UInt32 noDataTimeout, UInt32 completionTimeout,
                           IOByteCount reqCount) APPLE_KEXT_OVERRIDE;

    virtual IOReturn IsocIO(IOMemoryDescriptor *buffer, UInt64 frameStart, UInt32 numFrames,
                            void *frameList, USBDeviceAddress address, Endpoint *endpoint,
                            IOUSBCompletion *completion = 0) APPLE_KEXT_OVERRIDE;
    virtual IOReturn IsocIO(IOMemoryDescriptor *buffer, UInt64 frameStart, UInt32 numFrames,
                            void *frameList, USBDeviceAddress address, Endpoint *endpoint,
                            IOUSBCompletion *completion, UInt32 updateFrequency) APPLE_KEXT_OVERRIDE;
    // the bus frame, for class drivers that pace themselves against it
    virtual UInt64 GetFrameNumber();

    virtual IOReturn UIMReadWrite(IOMemoryDescriptor *buffer, USBDeviceAddress address,
                                   Endpoint *endpoint, bool isWrite) APPLE_KEXT_OVERRIDE;

private:
    PDPS4XHCIPort *fPort;
    IOReturn bulkIO(IOMemoryDescriptor *buffer, USBDeviceAddress address, Endpoint *endpoint,
                    IOUSBCompletion *completion, UInt32 timeoutMs, IOByteCount reqCount, bool in);
};

#endif // !_PDPS4_XHCI_USB_BUS_H
