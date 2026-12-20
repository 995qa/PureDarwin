# Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
add_kext_bundle(PDPS4Framebuffer.kext INFO_PLIST Info.plist KERNEL_PRIVATE
    BUNDLE_IDENTIFIER org.puredarwin.kext.PDPS4Framebuffer BUNDLE_VERSION 1.0.0)
set_property(TARGET PDPS4Framebuffer.kext PROPERTY OUTPUT_NAME PDPS4Framebuffer)

target_sources(PDPS4Framebuffer.kext PRIVATE PDPS4Framebuffer.cpp)
target_include_directories(PDPS4Framebuffer.kext PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../IOGraphicsFamily
    ${CMAKE_CURRENT_SOURCE_DIR}/../IOGraphicsFamily/IOKit
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Input/IOHIDFamily/IOHIDSystem
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Input/IOHIDFamily/IOHIDSystem/IOKit/hidsystem
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../xnu/EXTERNAL_HEADERS)
target_link_libraries(PDPS4Framebuffer.kext PRIVATE xnu_kernel_private_headers)
target_compile_options(PDPS4Framebuffer.kext PRIVATE
    -Wno-sign-conversion -Wno-implicit-int-conversion -Wno-shorten-64-to-32)
set_property(TARGET PDPS4Framebuffer.kext PROPERTY CXX_STANDARD 14)
install(TARGETS PDPS4Framebuffer.kext DESTINATION System/Library/Extensions COMPONENT BaseSystem)
