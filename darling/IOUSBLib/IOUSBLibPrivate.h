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
 * The objects of the IOUSBLib plug-in. Each object carries two interface
 * pointers, the IOCFPlugInInterface IOCreatePlugInInterfaceForService()
 * returns and the device or interface interface QueryInterface() returns;
 * a "self" argument is the address of one of them.
 */
#ifndef IOUSBLIB_PRIVATE_H
#define IOUSBLIB_PRIVATE_H

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/usb/IOUSBLib.h>
#include <stddef.h>
#include "IOUSBLibConnection.h"
#include "HostUSB.h"

#define USBLIB_CONTAINER(self, type, member) ((type *) ((char *) (self) - offsetof(type, member)))

/* The version GetIOUSBLibVersion reports: the one whose interfaces are implemented (900.4.2) */
#define USBLIB_VERSION_MAJOR 0x09
#define USBLIB_VERSION_MINOR_AND_BUG 0x42

/*
 * The device user client of iokitd (src/external/iokitd/src/IOUSBHostDevice.h
 * has the same numbers): connection type 0, selectors without arguments.
 */
enum {
	kUSBLibUserClientOpen,
	kUSBLibUserClientClose,
	kUSBLibUserClientRescan,
	kUSBLibUserClientReEnumerate,
};

typedef struct USBLibDevice {
	IOCFPlugInInterface *plugIn;
	IOUSBDeviceInterface942 *interface;
	uint32_t references;

	io_service_t service;
	io_connect_t connect;	/* the device's user client while open */
	USBLibConnection *connection;
	USBLibEventSource *events;

	HostUSBDevice host;	/* descriptors */
	uint32_t locationID;
	uint16_t address;
	uint8_t speed;
} USBLibDevice;

typedef struct USBLibInterface {
	IOCFPlugInInterface *plugIn;
	IOUSBInterfaceInterface942 *interface;
	uint32_t references;

	io_service_t service;
	io_service_t device;
	USBLibConnection *connection;
	USBLibEventSource *events;
	bool open;

	HostUSBDevice host;	/* descriptors */
	uint32_t locationID;
	uint8_t speed;
	uint8_t configuration;
	HostUSBInterface current;	/* the alternate setting in use */
} USBLibInterface;

void *USBLibDeviceCreate(void);
void *USBLibInterfaceCreate(void);

/* Helpers shared by both objects */
bool USBLibReadNumber(io_service_t service, CFStringRef key, uint32_t *value);
IOReturn USBLibCreateEventSource(USBLibEventSource **events, CFRunLoopSourceRef *source);
void USBLibVersion(NumVersion *ioUSBLibVersion, NumVersion *usbFamilyVersion);
IOReturn USBLibMicrosecondsInFrame(uint8_t speed, UInt32 *microseconds);

#endif
