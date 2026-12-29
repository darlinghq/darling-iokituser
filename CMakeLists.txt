project(IOKitUser)

remove_sdk_framework(IOKit)

add_compile_definitions(
	# from Xcode build files
	IOKIT
	__MigTypeCheck=1
	APPLE
	_ANSI_C_SOURCE
	volatile=__volatile
	HAVE_CFPLUGIN
	HAVE_CFURLACCESS
	DISPATCH_MACH_SPI=1
	OS_CRASH_ENABLE_EXPERIMENTAL_LIBTRACE=1

	# not in Xcode build files, but seems necessary to us
	PRIVATE
)

# The Intel slices use the 32-bit inode ABI here (arm64 only has 64-bit inodes). This is a
# per-slice compile option rather than a directory definition, so mig() does not see it; the
# .defs only use the Mach types, and the headers they import are compiled with these options.
darling_archs(iokit_intel_archs FAMILY x86)
darling_xarch_options(iokit_inode_options ARCHS ${iokit_intel_archs} OPTIONS -D_DARWIN_NO_64_BIT_INODE=1)
add_compile_options(${iokit_inode_options})

include_directories(
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/darling/include
	${CMAKE_CURRENT_SOURCE_DIR}/internal-include
	${CMAKE_CURRENT_SOURCE_DIR}/hid.subproj
	${CMAKE_CURRENT_BINARY_DIR}
	${CMAKE_CURRENT_BINARY_DIR}/pwr_mgt.subproj
	${CMAKE_CURRENT_BINARY_DIR}/kext.subproj
)

add_compile_options(
	-fconstant-cfstrings
	-Wno-error=int-conversion
)

set(MIG_ARCH "x86_64")
set(MIG_USER_SOURCE_SUFFIX "64.c")
set(MIG_USER_HEADER_SUFFIX "64.h")
set(MIG_SERVER_SOURCE_SUFFIX "Server64.c")
set(MIG_SERVER_HEADER_SUFFIX "Server64.h")
set(MIG_XTRACE_SUFFIX "XtraceMig64.c")
mig(iokitmig.defs)
set(MIG_NO_XTRACE 1)
mig(iokitdarling.defs)
unset(MIG_NO_XTRACE)

set(MIG_ARCH "i386")
set(MIG_USER_SOURCE_SUFFIX "32.c")
set(MIG_USER_HEADER_SUFFIX "32.h")
set(MIG_SERVER_SOURCE_SUFFIX "Server32.c")
set(MIG_SERVER_HEADER_SUFFIX "Server32.h")
set(MIG_XTRACE_SUFFIX "XtraceMig32.c")
mig(iokitmig.defs)
set(MIG_NO_XTRACE 1)
mig(iokitdarling.defs)
unset(MIG_NO_XTRACE)

unset(MIG_ARCH)
unset(MIG_USER_SOURCE_SUFFIX)
unset(MIG_USER_HEADER_SUFFIX)
unset(MIG_SERVER_SOURCE_SUFFIX)
unset(MIG_SERVER_HEADER_SUFFIX)
unset(MIG_XTRACE_SUFFIX)
#mig(hid.subproj/IOHIDEventSystemClientMIG.defs)
#mig(hid.subproj/IOHIDEventSystemMIG.defs)
mig(kext.subproj/kextmanager_mig.defs)
mig(pwr_mgt.subproj/powermanagement.defs)

add_custom_target(iokit_generate_mig
	DEPENDS
		${CMAKE_CURRENT_BINARY_DIR}/iokitmig32.c
		${CMAKE_CURRENT_BINARY_DIR}/iokitmig64.c
		${CMAKE_CURRENT_BINARY_DIR}/iokitdarling32.c
		${CMAKE_CURRENT_BINARY_DIR}/iokitdarling64.c
)

set(iokit_sources
	IOCFPlugIn.c
	IOCFSerialize.c
	IOCFUnserialize.tab.c
	IOCFURLAccess.c
	IODataQueueClient.c
	IOKitLib.c
	iokitdarling.c
	IOMIGMachPort.c
	IOSystemConfiguration.c
	#IOTrap.S # we don't need it and even if we did, our IOKit is in userspace, so we would have a define a custom `iokit_user_client_trap` function
	graphics.subproj/IOAccelSurfaceControl.c
	graphics.subproj/IODisplayLib.c
	graphics.subproj/IOGraphicsLib.c
	# The rest of Apple's newer IOKitLib is not built here, because Apple does not publish the
	# headers it needs: IOCircularDataQueue.c includes <IOKit/IOCircularDataQueueImplementation.h>
	# and display_port.subproj/{IODPPort,IODPHDMIController}.c include <IOKit/display_port/…> and
	# the private IOAVLib{Private,Util}.h. None of those exist in the published IOKitUser tree or
	# anywhere else in Darling, and Apple's own open-source build cannot compile them either.
	# hid.subproj/IOHIDEventLegacySupport.c needs the IOHID*LegacyEventData types, which Apple does
	# not publish either; nothing here calls it.
	hid.subproj/HIDConnectionBase.m
	hid.subproj/HIDDeviceBase.m
	hid.subproj/HIDElementBase.m
	hid.subproj/HIDEventBase.m
	hid.subproj/HIDServiceBase.m
	hid.subproj/HIDServiceClientBase.m
	hid.subproj/HIDSessionBase.m
	hid.subproj/IOHIDAnalytics.c
	hid.subproj/IOHIDConnectionFilter.c
	hid.subproj/IOHIDConnectionObjc.m
	hid.subproj/IOHIDDevice.c
	hid.subproj/IOHIDDeviceObjc.m
	hid.subproj/IOHIDElement.c
	hid.subproj/IOHIDElementObjc.m
	hid.subproj/IOHIDEvent.c
	hid.subproj/IOHIDEventObjc.m
	hid.subproj/IOHIDEventQueue.c
	hid.subproj/IOHIDEventServer.c
	hid.subproj/IOHIDEventSystem.c
	hid.subproj/IOHIDEventSystemClient.c
	hid.subproj/IOHIDEventSystemConnection.c
	hid.subproj/IOHIDEventSystemPrivate.c
	hid.subproj/IOHIDHelpersPrivate.c
	hid.subproj/IOHIDLibPrivate.c
	hid.subproj/IOHIDManager.c
	hid.subproj/IOHIDNotification.c
	hid.subproj/IOHIDPlugins.c
	hid.subproj/IOHIDPreferences.c
	hid.subproj/IOHIDQueue.c
	hid.subproj/IOHIDService.c
	hid.subproj/IOHIDServiceClient.c
	hid.subproj/IOHIDServiceClientObjc.m
	hid.subproj/IOHIDServiceConnectionCache.c
	hid.subproj/IOHIDServiceFilter.c
	hid.subproj/IOHIDServiceKeys.c
	hid.subproj/IOHIDServiceObjc.m
	hid.subproj/IOHIDSession.c
	hid.subproj/IOHIDSessionFilter.c
	hid.subproj/IOHIDSessionObjc.m
	hid.subproj/IOHIDTransaction.c
	hid.subproj/IOHIDUserDevice.c
	hid.subproj/IOHIDValue.c
	hidsystem.subproj/IOEventStatusAPI.c
	hidsystem.subproj/IOHIDLib.c
	kext.subproj/AdjustForNewSegmentLocation.cpp
	kext.subproj/Architectures.hpp
	kext.subproj/cross_link.c
	kext.subproj/fat_util.c
	kext.subproj/FileAbstraction.hpp
	kext.subproj/kernelmanagement_shims.c
	kext.subproj/KextManager.c
	kext.subproj/kextsplit.h
	kext.subproj/macho_util.c
	kext.subproj/MachOFileAbstraction.hpp
	kext.subproj/misc_util.c
	kext.subproj/OSKext.c
	kext.subproj/OSKextVersion.c
	kext.subproj/printPList_new.c
	kext.subproj/Trie.hpp
	network.subproj/IONetworkLib.c
	network.subproj/IOUserEthernetController.c
	platform.subproj/IOPlatformSupport.c
	ps.subproj/IOPowerSources.c
	ps.subproj/IOPowerSourcesPrivate.c
	pwr_mgt.subproj/IOPMAssertions.c
	pwr_mgt.subproj/IOPMAutoWake.c
	pwr_mgt.subproj/IOPMEnergyPrefs.c
	pwr_mgt.subproj/IOPMLib.c
	pwr_mgt.subproj/IOPMLibPrivate.c
	pwr_mgt.subproj/IOPMPowerNotifications.c
	pwr_mgt.subproj/IOPMRepeatingPower.c
	pwr_mgt.subproj/IOPMUPSPrefs.c
	usb.subproj/IOUSBLib.c

	iokitmig.c # it'll automatically include `${CMAKE_CURRENT_BINARY_DIR}/iokitmig32.c` or `${CMAKE_CURRENT_BINARY_DIR}/iokitmig64.c`, depending on what architecture we're building for
	#${CMAKE_CURRENT_BINARY_DIR}/hid.subproj/IOHIDEventSystemClientMIGUser.c
	#${CMAKE_CURRENT_BINARY_DIR}/hid.subproj/IOHIDEventSystemClientMIGServer.c
	#${CMAKE_CURRENT_BINARY_DIR}/hid.subproj/IOHIDEventSystemMIGUser.c
	#${CMAKE_CURRENT_BINARY_DIR}/hid.subproj/IOHIDEventSystemMIGServer.h
	${CMAKE_CURRENT_BINARY_DIR}/kext.subproj/kextmanager_migUser.c
	${CMAKE_CURRENT_BINARY_DIR}/pwr_mgt.subproj/powermanagementUser.c
)

set_source_files_properties(kext.subproj/cross_link.c PROPERTIES
	COMPILE_FLAGS " -DKERNEL"
)

set_source_files_properties(kext.subproj/kernelmanagement_shims.c PROPERTIES
	COMPILE_FLAGS "-x objective-c"
)

set(DYLIB_CURRENT_VERSION "275.0.0")

set(FRAMEWORK_VERSION "A")

generate_sdk_framework(IOKit
    VERSION ${FRAMEWORK_VERSION}
    HEADER "darling/include/IOKit"
)

add_framework(IOKit CURRENT_VERSION FAT
	VERSION ${FRAMEWORK_VERSION}
	SOURCES
		${iokit_sources}
	DEPENDENCIES
		system
		CoreFoundation
		energytrace
		cxx
		objc
		z
		DiagnosticMessagesClient
		libkxld
)

add_dependencies(IOKit
	iokit_generate_mig
)
# IOHIDLib: the user-space half of IOHIDDevice. IOHIDDeviceCreate() loads it
# through the IOCFPlugInTypes property of an IOHIDDevice service and talks to
# the service's user client with it.
include(darling_bundle)

set(IOHIDFAMILY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/darling/submodules/IOHIDFamily)
set(IOHIDLIB_DIR ${IOHIDFAMILY_DIR}/IOHIDLib)

set(iohidlib_objc_sources
	${IOHIDLIB_DIR}/HIDLibElement.m
	${IOHIDLIB_DIR}/IOHIDDeviceClass.m
	${IOHIDLIB_DIR}/IOHIDIUnknown2.m
	${IOHIDLIB_DIR}/IOHIDObsoleteDeviceClass.m
	${IOHIDLIB_DIR}/IOHIDTransactionClass.m
)
set(iohidlib_objcxx_sources
	${IOHIDLIB_DIR}/IOHIDQueueClass.mm
	${CMAKE_CURRENT_SOURCE_DIR}/darling/IOHIDLib/IOHIDLibFactory.mm
)

set_source_files_properties(${iohidlib_objc_sources} PROPERTIES COMPILE_FLAGS "-fobjc-arc -x objective-c")
set_source_files_properties(${iohidlib_objcxx_sources} PROPERTIES COMPILE_FLAGS "-fobjc-arc -x objective-c++")
set_source_files_properties(${IOHIDLIB_DIR}/IOHIDIUnknown.cpp PROPERTIES COMPILE_FLAGS "-x c++")

add_darling_bundle(IOHIDLib ""
	${iohidlib_objc_sources}
	${iohidlib_objcxx_sources}
	${IOHIDLIB_DIR}/IOHIDIUnknown.cpp
)
make_fat(IOHIDLib)
target_include_directories(IOHIDLib PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/darling/IOHIDLib
	${IOHIDLIB_DIR}
	${IOHIDFAMILY_DIR}/IOHIDFamily
	${IOHIDFAMILY_DIR}/IOHIDSystem/IOKit/hidsystem
)
target_compile_options(IOHIDLib PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/darling/IOHIDLib/IOHIDLibCompat.h)
target_link_libraries(IOHIDLib IOKit CoreFoundation Foundation objc system cxx)
set_target_properties(IOHIDLib PROPERTIES
	OUTPUT_NAME "IOHIDLib"
	PREFIX ""
	SUFFIX ""
)

set(IOHIDLIB_PLUGIN_DIR libexec/darling/System/Library/Extensions/IOHIDFamily.kext/Contents/PlugIns/IOHIDLib.plugin/Contents)
install(TARGETS IOHIDLib DESTINATION ${IOHIDLIB_PLUGIN_DIR}/MacOS)
install(FILES darling/IOHIDLib/Info.plist DESTINATION ${IOHIDLIB_PLUGIN_DIR})

# IOUSBLib: the user-space half of IOUSBHostDevice and IOUSBHostInterface.
# IOCreatePlugInInterfaceForService() loads it through the IOCFPlugInTypes
# property iokitd gives those services. It talks to the host device through
# usbfs with iokitd's HostUSB.c, in the client's own process.
set(IOKITD_SRC_DIR ${CMAKE_SOURCE_DIR}/src/external/iokitd/src)
set(IOKITD_HOSTUSB_H "")
if (EXISTS ${IOKITD_SRC_DIR}/HostUSB.h)
	file(STRINGS ${IOKITD_SRC_DIR}/HostUSB.h IOKITD_HOSTUSB_H REGEX "HostUSBReadAddress")
endif ()
if (NOT IOKITD_HOSTUSB_H)
	message(FATAL_ERROR "IOUSBLib compiles HostUSB.c of darling-iokitd, and the one in ${IOKITD_SRC_DIR} "
		"is missing or too old. Update the src/external/iokitd submodule.")
endif ()
add_darling_bundle(IOUSBLib ""
	darling/IOUSBLib/IOUSBLibFactory.c
	darling/IOUSBLib/IOUSBLibConnection.c
	darling/IOUSBLib/IOUSBDeviceClass.c
	darling/IOUSBLib/IOUSBInterfaceClass.c
	${IOKITD_SRC_DIR}/HostUSB.c
)
# No i386 slice: HostUSB.c spells out the usbfs structures of 64-bit hosts,
# and macOS 11 and later, which IOUSBHostDevice belongs to, run 64-bit code
# only.
target_include_directories(IOUSBLib PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/darling/IOUSBLib
	${IOKITD_SRC_DIR}
)
target_link_libraries(IOUSBLib IOKit CoreFoundation system)
set_target_properties(IOUSBLib PROPERTIES
	OUTPUT_NAME "IOUSBLib"
	PREFIX ""
	SUFFIX ""
)

set(IOUSBLIB_PLUGIN_DIR libexec/darling/System/Library/Extensions/IOUSBHostFamily.kext/Contents/PlugIns/IOUSBLib.bundle/Contents)
install(TARGETS IOUSBLib DESTINATION ${IOUSBLIB_PLUGIN_DIR}/MacOS)
install(FILES darling/IOUSBLib/Info.plist DESTINATION ${IOUSBLIB_PLUGIN_DIR})

# The ppc slice (opt-in, see cmake/darling_ppc.cmake): the core of the framework as Mac OS X 10.4 and 10.5 had it, the
# I/O Registry, services and user clients (IOKitLib), the CF serialization, CFPlugIn loading, data queues, the graphics
# and display functions, and the system power calls (IOPMLib; IOSystemConfiguration.c loads SystemConfiguration at run
# time). The HID system and HID manager (their private headers need Blocks and os_log), kext management, the private
# power management calls, power sources and networking are not part of it yet.
if (DARLING_PPC)
	set(cf_ppc_mirror_dir "${CMAKE_BINARY_DIR}/src/external/corefoundation/ppc-mirror")
	darling_ppc_library(IOKit
		SOURCES
			IOCFPlugIn.c
			IOCFSerialize.c
			IOCFUnserialize.tab.c
			IOCFURLAccess.c
			IODataQueueClient.c
			IOKitLib.c
			IOSystemConfiguration.c
			iokitdarling.c
			graphics.subproj/IOAccelSurfaceControl.c
			graphics.subproj/IODisplayLib.c
			graphics.subproj/IOGraphicsLib.c
			iokitmig.c
			pwr_mgt.subproj/IOPMLib.c
		COMPILE_DEPENDS "${cf_ppc_mirror_dir}/corefoundation.stamp"
		INCLUDE_DIRECTORIES "${cf_ppc_mirror_dir}/corefoundation" "${cf_ppc_mirror_dir}/corefoundation/include"
		COMPILE_OPTIONS -fconstant-cfstrings
		OUTPUT_NAME IOKit
		INSTALL_NAME /System/Library/Frameworks/IOKit.framework/Versions/A/IOKit
		COMPATIBILITY_VERSION 1.0.0
		CURRENT_VERSION ${DYLIB_CURRENT_VERSION}
		LIBRARIES system CoreFoundation
		STATIC_LIBGCC)
	add_dependencies(IOKit_ppc cf_ppc_mirror iokit_generate_mig)
	darling_ppc_merge(IOKit IOKit)
endif ()
