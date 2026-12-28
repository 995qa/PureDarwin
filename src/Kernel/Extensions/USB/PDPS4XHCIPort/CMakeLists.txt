# Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
# PDPS4XHCIPort: xHCI host controller driver for the PS4 southbridge.
add_kext_bundle(PDPS4XHCIPort.kext INFO_PLIST Info.plist KERNEL_PRIVATE
    BUNDLE_IDENTIFIER org.puredarwin.kext.PDPS4XHCIPort BUNDLE_VERSION 1.0.0)
set_property(TARGET PDPS4XHCIPort.kext PROPERTY OUTPUT_NAME PDPS4XHCIPort)

target_sources(PDPS4XHCIPort.kext PRIVATE
    PDPS4XHCIPort.cpp
    PDPS4XHCIMassStorageDisk.cpp
    PDPS4XHCIUSBBus.cpp
)

target_include_directories(PDPS4XHCIPort.kext PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Platform/IOPCIFamily/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Storage/IOStorageFamily/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Input/IOHIDFamily/IOHIDSystem
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Input/IOHIDFamily/include)
target_link_libraries(PDPS4XHCIPort.kext PRIVATE xnu_kernel_private_headers IOUSBFamilyHeaders)
target_compile_options(PDPS4XHCIPort.kext PRIVATE
    -Wno-sign-conversion -Wno-implicit-int-conversion -Wno-shorten-64-to-32
    -Wno-unused-variable -Wno-unused-function -Wno-cast-qual)
set_property(TARGET PDPS4XHCIPort.kext PROPERTY CXX_STANDARD 14)
install(TARGETS PDPS4XHCIPort.kext DESTINATION System/Library/Extensions COMPONENT BaseSystem)
