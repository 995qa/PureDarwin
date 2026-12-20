# Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
add_kext_bundle(PDPS4BlockDevice.kext INFO_PLIST Info.plist KERNEL_PRIVATE
    BUNDLE_IDENTIFIER org.puredarwin.kext.PDPS4BlockDevice BUNDLE_VERSION 1.0.0)
set_property(TARGET PDPS4BlockDevice.kext PROPERTY OUTPUT_NAME PDPS4BlockDevice)

target_sources(PDPS4BlockDevice.kext PRIVATE PDPS4BlockDevice.cpp)
target_include_directories(PDPS4BlockDevice.kext PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Storage/IOStorageFamily/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../xnu/EXTERNAL_HEADERS)
target_link_libraries(PDPS4BlockDevice.kext PRIVATE xnu_kernel_private_headers)
set_property(TARGET PDPS4BlockDevice.kext PROPERTY CXX_STANDARD 14)
add_dependencies(PDPS4BlockDevice.kext IOStorageFamily)
install(TARGETS PDPS4BlockDevice.kext DESTINATION System/Library/Extensions COMPONENT BaseSystem)
