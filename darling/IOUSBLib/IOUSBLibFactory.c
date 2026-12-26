/*
 This file is part of Darling.

 Copyright (C) 2026 Darling Developers

 Darling is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Darling is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/


/*
 * Factory of the IOUSBLib plug-in (Info.plist): the device and interface user
 * client types of IOKit/usb/IOUSBLib.h, and helpers both objects share.
 */

#include "IOUSBLibPrivate.h"

#include <IOKit/IOKitLib.h>

void *IOUSBLibFactory(CFAllocatorRef allocator, CFUUIDRef typeID);

void *IOUSBLibFactory(CFAllocatorRef allocator, CFUUIDRef typeID)
{
	(void) allocator;
	if (CFEqual(typeID, kIOUSBDeviceUserClientTypeID))
		return USBLibDeviceCreate();
	if (CFEqual(typeID, kIOUSBInterfaceUserClientTypeID))
		return USBLibInterfaceCreate();
	return NULL;
}

bool USBLibReadNumber(io_service_t service, CFStringRef key, uint32_t *value)
{
	CFTypeRef property = IORegistryEntryCreateCFProperty(service, key, NULL, 0);
	if (!property)
		return false;
	bool ok = false;
	if (CFGetTypeID(property) == CFNumberGetTypeID()) {
		SInt64 number;
		ok = CFNumberGetValue(property, kCFNumberSInt64Type, &number);
		if (ok)
			*value = (uint32_t) number;
	}
	CFRelease(property);
	return ok;
}

IOReturn USBLibCreateEventSource(USBLibEventSource **events, CFRunLoopSourceRef *source)
{
	if (!*events) {
		*events = USBLibEventSourceCreate();
		if (!*events)
			return kIOReturnNoMemory;
	}
	/* The caller gets a reference of its own (and releases it) */
	*source = (CFRunLoopSourceRef) CFRetain(USBLibEventSourceGetRunLoopSource(*events));
	return kIOReturnSuccess;
}

void USBLibVersion(NumVersion *ioUSBLibVersion, NumVersion *usbFamilyVersion)
{
	NumVersion version = {
		.majorRev = USBLIB_VERSION_MAJOR,
		.minorAndBugRev = USBLIB_VERSION_MINOR_AND_BUG,
		.stage = finalStage,
		.nonRelRev = 0,
	};
	if (ioUSBLibVersion)
		*ioUSBLibVersion = version;
	if (usbFamilyVersion)
		*usbFamilyVersion = version;
}

IOReturn USBLibMicrosecondsInFrame(uint8_t speed, UInt32 *microseconds)
{
	/* A full-speed frame is 1 ms; from high speed on, a microframe is 125 us */
	*microseconds = speed >= kUSBDeviceSpeedHigh ? kUSBHighSpeedMicrosecondsInFrame : kUSBFullSpeedMicrosecondsInFrame;
	return kIOReturnSuccess;
}
