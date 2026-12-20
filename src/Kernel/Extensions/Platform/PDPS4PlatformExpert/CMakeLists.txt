# Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
add_kext_bundle(PDPS4PlatformExpert INFO_PLIST Info.plist KERNEL_PRIVATE
    BUNDLE_IDENTIFIER org.puredarwin.kext.PDPS4PlatformExpert BUNDLE_VERSION 1.0.0)

target_sources(PDPS4PlatformExpert PRIVATE
    PDPS4PlatformExpert.cpp
    PDPS4CPU.cpp
    PDPS4NVRAM.cpp
)

target_link_libraries(PDPS4PlatformExpert PRIVATE xnu_kernel_private_headers)
set_property(TARGET PDPS4PlatformExpert PROPERTY CXX_STANDARD 14)
install(TARGETS PDPS4PlatformExpert DESTINATION System/Library/Extensions COMPONENT BaseSystem)
