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
 * IOUSBDeviceInterface942 for an IOUSBHostDevice of iokitd. Requests go to
 * the host device through usbfs (IOUSBLibConnection.h); the exclusive open
 * goes through the device's user client, so that it holds across processes.
 *
 * Not available on the host: isochronous transfers, bus frame numbers,
 * suspend, extra power, and notifications through a Mach port (only the
 * run loop source of CreateDeviceAsyncEventSource delivers completions).
 */

#include "IOUSBLibPrivate.h"

#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <mach/mach.h>
#include <stdlib.h>
#include <string.h>

static USBLibDevice *from_plugin(void *self)
{
	return USBLIB_CONTAINER(self, USBLibDevice, plugIn);
}

static USBLibDevice *from_device(void *self)
{
	return USBLIB_CONTAINER(self, USBLibDevice, interface);
}

/* --- IUnknown ------------------------------------------------------------ */

static bool is_device_interface(CFUUIDRef uuid)
{
	return CFEqual(uuid, kIOUSBDeviceInterfaceID) || CFEqual(uuid, kIOUSBDeviceInterfaceID182)
		|| CFEqual(uuid, kIOUSBDeviceInterfaceID187) || CFEqual(uuid, kIOUSBDeviceInterfaceID197)
		|| CFEqual(uuid, kIOUSBDeviceInterfaceID245) || CFEqual(uuid, kIOUSBDeviceInterfaceID300)
		|| CFEqual(uuid, kIOUSBDeviceInterfaceID320) || CFEqual(uuid, kIOUSBDeviceInterfaceID400)
		|| CFEqual(uuid, kIOUSBDeviceInterfaceID500) || CFEqual(uuid, kIOUSBDeviceInterfaceID650)
		|| CFEqual(uuid, kIOUSBDeviceInterfaceID942);
}

static ULONG device_AddRef(USBLibDevice *d)
{
	return __atomic_add_fetch(&d->references, 1, __ATOMIC_RELAXED);
}

static ULONG device_Release(USBLibDevice *d)
{
	ULONG left = __atomic_sub_fetch(&d->references, 1, __ATOMIC_ACQ_REL);
	if (left)
		return left;

	if (d->connection)
		USBLibAbortOwner(d->connection, d);
	if (d->connect) {
		IOConnectCallScalarMethod(d->connect, kUSBLibUserClientClose, NULL, 0, NULL, NULL);
		IOServiceClose(d->connect);
	}
	USBLibConnectionRelease(d->connection);
	USBLibEventSourceClose(d->events);
	if (d->service)
		IOObjectRelease(d->service);
	HostUSBClearDevice(&d->host);
	free(d);
	return 0;
}

static HRESULT device_QueryInterface(USBLibDevice *d, REFIID iid, LPVOID *ppv)
{
	CFUUIDRef uuid = CFUUIDCreateFromUUIDBytes(NULL, iid);
	HRESULT result = S_OK;
	if (CFEqual(uuid, IUnknownUUID) || CFEqual(uuid, kIOCFPlugInInterfaceID))
		*ppv = &d->plugIn;
	else if (is_device_interface(uuid))
		*ppv = &d->interface;
	else {
		*ppv = NULL;
		result = E_NOINTERFACE;
	}
	CFRelease(uuid);
	if (result == S_OK)
		device_AddRef(d);
	return result;
}

static HRESULT plugin_QueryInterface(void *self, REFIID iid, LPVOID *ppv)
{
	return device_QueryInterface(from_plugin(self), iid, ppv);
}

static ULONG plugin_AddRef(void *self)
{
	return device_AddRef(from_plugin(self));
}

static ULONG plugin_Release(void *self)
{
	return device_Release(from_plugin(self));
}

static HRESULT dev_QueryInterface(void *self, REFIID iid, LPVOID *ppv)
{
	return device_QueryInterface(from_device(self), iid, ppv);
}

static ULONG dev_AddRef(void *self)
{
	return device_AddRef(from_device(self));
}

static ULONG dev_Release(void *self)
{
	return device_Release(from_device(self));
}

/* --- IOCFPlugInInterface ------------------------------------------------- */

static IOReturn plugin_Probe(void *self, CFDictionaryRef table, io_service_t service, SInt32 *order)
{
	(void) self;
	(void) table;
	(void) order;
	return IOObjectConformsTo(service, "IOUSBHostDevice") ? kIOReturnSuccess : kIOReturnBadArgument;
}

static IOReturn plugin_Start(void *self, CFDictionaryRef table, io_service_t service)
{
	USBLibDevice *d = from_plugin(self);
	(void) table;

	uint32_t location, address, speed = 0;
	if (!USBLibReadNumber(service, CFSTR("locationID"), &location))
		return kIOReturnNoDevice;
	if (!USBLibReadNumber(service, CFSTR(kUSBHostDevicePropertyAddress), &address)
			&& !USBLibReadNumber(service, CFSTR("USB Address"), &address))
		return kIOReturnNoDevice;
	USBLibReadNumber(service, CFSTR(kUSBDevicePropertySpeed), &speed);

	/* The bus number is the top byte of the location (iokitd's HostUSBLocationID) */
	int busnum = (int) (location >> 24);
	/* From sysfs: making the plug-in, as programs do to list devices, must not
	 * wake a suspended one */
	if (HostUSBReadAddress(busnum, (int) address, &d->host) < 0)
		return errno == ENOENT ? kIOReturnNoDevice : USBLibErrnoToIOReturn(errno);

	d->connection = USBLibConnectionGet(busnum, (int) address);
	if (!d->connection) {
		HostUSBClearDevice(&d->host);
		return kIOReturnNoMemory;
	}
	d->locationID = location;
	d->address = (uint16_t) address;
	d->speed = (uint8_t) speed;
	IOObjectRetain(service);
	d->service = service;
	return kIOReturnSuccess;
}

static IOReturn plugin_Stop(void *self)
{
	(void) self;
	return kIOReturnSuccess;
}

/* --- IOUSBDeviceInterface942 --------------------------------------------- */

static IOReturn dev_CreateDeviceAsyncEventSource(void *self, CFRunLoopSourceRef *source)
{
	return USBLibCreateEventSource(&from_device(self)->events, source);
}

static CFRunLoopSourceRef dev_GetDeviceAsyncEventSource(void *self)
{
	return USBLibEventSourceGetRunLoopSource(from_device(self)->events);
}

static IOReturn dev_CreateDeviceAsyncPort(void *self, mach_port_t *port)
{
	(void) self;
	*port = MACH_PORT_NULL;
	return kIOReturnUnsupported;
}

static mach_port_t dev_GetDeviceAsyncPort(void *self)
{
	(void) self;
	return MACH_PORT_NULL;
}

static IOReturn dev_USBDeviceOpen(void *self)
{
	USBLibDevice *d = from_device(self);
	if (d->connect)
		return kIOReturnSuccess;

	io_connect_t connect;
	IOReturn result = IOServiceOpen(d->service, mach_task_self(), 0, &connect);
	if (result != kIOReturnSuccess)
		return result;
	result = IOConnectCallScalarMethod(connect, kUSBLibUserClientOpen, NULL, 0, NULL, NULL);
	if (result == kIOReturnSuccess) {
		/* The host device must be ours to use too */
		result = USBLibConnectionOpen(d->connection);
		if (result != kIOReturnSuccess)
			IOConnectCallScalarMethod(connect, kUSBLibUserClientClose, NULL, 0, NULL, NULL);
	}
	if (result != kIOReturnSuccess) {
		IOServiceClose(connect);
		return result;
	}
	d->connect = connect;
	return kIOReturnSuccess;
}

static IOReturn dev_USBDeviceClose(void *self)
{
	USBLibDevice *d = from_device(self);
	if (!d->connect)
		return kIOReturnNotOpen;
	USBLibAbortOwner(d->connection, d);
	IOConnectCallScalarMethod(d->connect, kUSBLibUserClientClose, NULL, 0, NULL, NULL);
	IOServiceClose(d->connect);
	d->connect = IO_OBJECT_NULL;
	return kIOReturnSuccess;
}

static IOReturn dev_USBDeviceOpenSeize(void *self)
{
	/* Another process's open cannot be taken over; this is a plain open */
	return dev_USBDeviceOpen(self);
}

#define DEVICE_FIELD(name, type, field)					\
	static IOReturn dev_##name(void *self, type *value)		\
	{								\
		*value = from_device(self)->host.field;			\
		return kIOReturnSuccess;				\
	}

DEVICE_FIELD(GetDeviceClass, UInt8, bDeviceClass)
DEVICE_FIELD(GetDeviceSubClass, UInt8, bDeviceSubClass)
DEVICE_FIELD(GetDeviceProtocol, UInt8, bDeviceProtocol)
DEVICE_FIELD(GetDeviceVendor, UInt16, idVendor)
DEVICE_FIELD(GetDeviceProduct, UInt16, idProduct)
DEVICE_FIELD(GetDeviceReleaseNumber, UInt16, bcdDevice)
DEVICE_FIELD(GetNumberOfConfigurations, UInt8, bNumConfigurations)
DEVICE_FIELD(USBGetManufacturerStringIndex, UInt8, iManufacturer)
DEVICE_FIELD(USBGetProductStringIndex, UInt8, iProduct)
DEVICE_FIELD(USBGetSerialNumberStringIndex, UInt8, iSerialNumber)

static IOReturn dev_GetDeviceAddress(void *self, USBDeviceAddress *address)
{
	*address = from_device(self)->address;
	return kIOReturnSuccess;
}

static IOReturn dev_GetDeviceBusPowerAvailable(void *self, UInt32 *power)
{
	/* In units of 2 mA, as bMaxPower: what a port of the device's speed
	 * supplies by the USB specifications (500 mA, 900 mA from USB 3) */
	*power = from_device(self)->speed >= kUSBDeviceSpeedSuper ? 450 : 250;
	return kIOReturnSuccess;
}

static IOReturn dev_GetDeviceSpeed(void *self, UInt8 *speed)
{
	*speed = from_device(self)->speed;
	return kIOReturnSuccess;
}

static IOReturn dev_GetLocationID(void *self, UInt32 *location)
{
	*location = from_device(self)->locationID;
	return kIOReturnSuccess;
}

static IOReturn dev_GetConfigurationDescriptorPtr(void *self, UInt8 index, IOUSBConfigurationDescriptorPtr *descriptor)
{
	size_t length;
	const uint8_t *configuration = HostUSBConfiguration(&from_device(self)->host, index, &length);
	if (!configuration)
		return kIOUSBConfigNotFound;
	*descriptor = (IOUSBConfigurationDescriptorPtr) configuration;
	return kIOReturnSuccess;
}

static IOReturn dev_GetConfiguration(void *self, UInt8 *value)
{
	uint32_t configuration;
	/* iokitd keeps it current, including after another process set it */
	if (!USBLibReadNumber(from_device(self)->service, CFSTR(kUSBHostDevicePropertyCurrentConfiguration), &configuration))
		return kIOReturnNoDevice;
	*value = (UInt8) configuration;
	return kIOReturnSuccess;
}

static IOReturn dev_SetConfiguration(void *self, UInt8 value)
{
	USBLibDevice *d = from_device(self);
	if (!d->connect)
		return kIOReturnNotOpen;
	if (USBLibConnectionGone(d->connection))
		return kIOReturnNoDevice;

	UInt8 current;
	if (dev_GetConfiguration(self, &current) == kIOReturnSuccess && current == value)
		return kIOReturnSuccess;

	int r = HostUSBSetConfiguration(USBLibConnectionFD(d->connection), value);
	if (r < 0)
		return USBLibErrnoToIOReturn(-r);
	/* Have the new configuration's interfaces published before this returns */
	IOConnectCallScalarMethod(d->connect, kUSBLibUserClientRescan, NULL, 0, NULL, NULL);
	return kIOReturnSuccess;
}

static IOReturn dev_GetBusFrameNumber(void *self, UInt64 *frame, AbsoluteTime *atTime)
{
	(void) self;
	(void) frame;
	(void) atTime;
	return kIOReturnUnsupported;
}

static IOReturn dev_ResetDevice(void *self)
{
	USBLibDevice *d = from_device(self);
	if (!d->connect)
		return kIOReturnNotOpen;
	return USBLibReset(d->connection);
}

static int request_interface(USBLibDevice *d, const IOUSBDevRequest *request)
{
	UInt8 value;
	if (dev_GetConfiguration(&d->interface, &value) != kIOReturnSuccess)
		return -1;
	return USBLibRequestInterface(&d->host, value, request);
}

static IOReturn device_request(USBLibDevice *d, IOUSBDevRequest *request, uint32_t timeout)
{
	if (request->wLength && !request->pData)
		return kIOReturnBadArgument;
	uint32_t done = 0;
	IOReturn result = USBLibControl(d->connection, request, request_interface(d, request), timeout, d, &done);
	request->wLenDone = done;
	return result;
}

static IOReturn dev_DeviceRequest(void *self, IOUSBDevRequest *request)
{
	return device_request(from_device(self), request, kUSBDefaultControlNoDataTimeoutMS);
}

/* The host has one timeout per request: the completion timeout when there is one */
static uint32_t request_timeout(const IOUSBDevRequestTO *request)
{
	return request->completionTimeout ? request->completionTimeout : request->noDataTimeout;
}

static void copy_request(IOUSBDevRequest *to, const IOUSBDevRequestTO *from)
{
	to->bmRequestType = from->bmRequestType;
	to->bRequest = from->bRequest;
	to->wValue = from->wValue;
	to->wIndex = from->wIndex;
	to->wLength = from->wLength;
	to->pData = from->pData;
	to->wLenDone = 0;
}

static IOReturn dev_DeviceRequestTO(void *self, IOUSBDevRequestTO *request)
{
	IOUSBDevRequest plain;
	copy_request(&plain, request);
	IOReturn result = device_request(from_device(self), &plain, request_timeout(request));
	request->wLenDone = plain.wLenDone;
	return result;
}

static IOReturn dev_DeviceRequestAsync(void *self, IOUSBDevRequest *request, IOAsyncCallback1 callback, void *refcon)
{
	USBLibDevice *d = from_device(self);
	if (request->wLength && !request->pData)
		return kIOReturnBadArgument;
	return USBLibControlAsync(d->connection, request, request_interface(d, request), kUSBDefaultControlNoDataTimeoutMS,
			d, d->events, callback, refcon);
}

static IOReturn dev_DeviceRequestAsyncTO(void *self, IOUSBDevRequestTO *request, IOAsyncCallback1 callback, void *refcon)
{
	USBLibDevice *d = from_device(self);
	IOUSBDevRequest plain;
	copy_request(&plain, request);
	if (plain.wLength && !plain.pData)
		return kIOReturnBadArgument;
	return USBLibControlAsync(d->connection, &plain, request_interface(d, &plain), request_timeout(request), d,
			d->events, callback, refcon);
}

static IOReturn dev_CreateInterfaceIterator(void *self, IOUSBFindInterfaceRequest *request, io_iterator_t *iterator)
{
	USBLibDevice *d = from_device(self);
	CFMutableDictionaryRef matching = IOServiceMatching("IOUSBHostInterface");
	if (!matching)
		return kIOReturnNoMemory;

	/* This device's interfaces: the services it provides */
	uint64_t entryID;
	IOReturn result = IORegistryEntryGetRegistryEntryID(d->service, &entryID);
	if (result != kIOReturnSuccess) {
		CFRelease(matching);
		return result;
	}
	CFMutableDictionaryRef parent = IORegistryEntryIDMatching(entryID);
	if (!parent) {
		CFRelease(matching);
		return kIOReturnNoMemory;
	}
	CFDictionarySetValue(matching, CFSTR(kIOParentMatchKey), parent);
	CFRelease(parent);

	struct {
		UInt16 value;
		CFStringRef key;
	} fields[] = {
		{ request->bInterfaceClass, CFSTR(kUSBHostMatchingPropertyInterfaceClass) },
		{ request->bInterfaceSubClass, CFSTR(kUSBHostMatchingPropertyInterfaceSubClass) },
		{ request->bInterfaceProtocol, CFSTR(kUSBHostMatchingPropertyInterfaceProtocol) },
		{ request->bAlternateSetting, CFSTR("bAlternateSetting") },
	};
	for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
		if (fields[i].value == kIOUSBFindInterfaceDontCare)
			continue;
		SInt32 value = fields[i].value;
		CFNumberRef number = CFNumberCreate(NULL, kCFNumberSInt32Type, &value);
		CFDictionarySetValue(matching, fields[i].key, number);
		CFRelease(number);
	}
	/* Consumes matching */
	return IOServiceGetMatchingServices(kIOMasterPortDefault, matching, iterator);
}

static IOReturn dev_USBDeviceSuspend(void *self, Boolean suspend)
{
	(void) self;
	(void) suspend;
	return kIOReturnUnsupported;
}

static IOReturn dev_USBDeviceAbortPipeZero(void *self)
{
	USBLibAbort(from_device(self)->connection, NULL, 0, kIOReturnAborted);
	return kIOReturnSuccess;
}

static IOReturn dev_USBDeviceReEnumerate(void *self, UInt32 options)
{
	USBLibDevice *d = from_device(self);
	/* Taking the device from its kernel drivers and handing it back is not
	 * done; usbfs claims are per interface */
	if (options & (kUSBReEnumerateCaptureDeviceMask | kUSBReEnumerateReleaseDeviceMask))
		return kIOReturnUnsupported;
	if (!d->connect)
		return kIOReturnNotOpen;
	if (USBLibConnectionGone(d->connection))
		return kIOReturnNoDevice;
	int r = HostUSBReset(USBLibConnectionFD(d->connection));
	if (r < 0 && r != -ENODEV)
		return USBLibErrnoToIOReturn(-r);
	/* The address can stay the same: the objects of the new attachment must not
	 * share the claims and transfers of this one */
	USBLibConnectionRetire(d->connection);
	/* The device comes back as a new IOUSBHostDevice; this object is done with it */
	IOConnectCallScalarMethod(d->connect, kUSBLibUserClientReEnumerate, NULL, 0, NULL, NULL);
	return kIOReturnSuccess;
}

static IOReturn dev_GetBusMicroFrameNumber(void *self, UInt64 *frame, AbsoluteTime *atTime)
{
	return dev_GetBusFrameNumber(self, frame, atTime);
}

static IOReturn dev_GetIOUSBLibVersion(void *self, NumVersion *ioUSBLibVersion, NumVersion *usbFamilyVersion)
{
	(void) self;
	USBLibVersion(ioUSBLibVersion, usbFamilyVersion);
	return kIOReturnSuccess;
}

static IOReturn dev_GetUSBDeviceInformation(void *self, UInt32 *info)
{
	USBLibDevice *d = from_device(self);
	if (!HostUSBPresent(d->host.busnum, d->host.devnum))
		return kIOReturnNoDevice;
	*info = kUSBInformationDeviceIsConnectedMask | kUSBInformationDeviceIsEnabledMask;
	return kIOReturnSuccess;
}

static IOReturn dev_RequestExtraPower(void *self, UInt32 type, UInt32 requested, UInt32 *available)
{
	(void) self;
	(void) type;
	(void) requested;
	*available = 0;
	return kIOReturnUnsupported;
}

static IOReturn dev_ReturnExtraPower(void *self, UInt32 type, UInt32 returned)
{
	(void) self;
	(void) type;
	(void) returned;
	return kIOReturnUnsupported;
}

static IOReturn dev_GetExtraPowerAllocated(void *self, UInt32 type, UInt32 *allocated)
{
	(void) self;
	(void) type;
	*allocated = 0;
	return kIOReturnSuccess;
}

static IOReturn dev_GetBandwidthAvailableForDevice(void *self, UInt32 *bandwidth)
{
	(void) self;
	(void) bandwidth;
	return kIOReturnUnsupported;
}

static IOReturn dev_SetConfigurationV2(void *self, UInt8 value, bool startMatching, bool remoteWakeup)
{
	(void) startMatching;
	(void) remoteWakeup;
	return dev_SetConfiguration(self, value);
}

static IOReturn dev_RegisterForNotification(void *self, UInt64 mask, IOAsyncCallback2 callback, void *refcon, UInt64 *token)
{
	(void) self;
	(void) mask;
	(void) callback;
	(void) refcon;
	(void) token;
	return kIOReturnUnsupported;
}

static IOReturn dev_UnregisterNotification(void *self, UInt64 token)
{
	(void) self;
	(void) token;
	return kIOReturnUnsupported;
}

static IOReturn dev_AcknowledgeNotification(void *self, UInt64 token)
{
	(void) self;
	(void) token;
	return kIOReturnUnsupported;
}

/* Notifications through a port are not available */
static IONotificationPortRef dev_GetDeviceAsyncNotificationPort(void *self)
{
	(void) self;
	return NULL;
}

static IOCFPlugInInterface plugin_vtable = {
	.QueryInterface = plugin_QueryInterface,
	.AddRef = plugin_AddRef,
	.Release = plugin_Release,
	.version = 1,
	.revision = 0,
	.Probe = plugin_Probe,
	.Start = plugin_Start,
	.Stop = plugin_Stop,
};

static IOUSBDeviceInterface942 device_vtable = {
	.QueryInterface = dev_QueryInterface,
	.AddRef = dev_AddRef,
	.Release = dev_Release,
	.CreateDeviceAsyncEventSource = dev_CreateDeviceAsyncEventSource,
	.GetDeviceAsyncEventSource = dev_GetDeviceAsyncEventSource,
	.CreateDeviceAsyncPort = dev_CreateDeviceAsyncPort,
	.GetDeviceAsyncPort = dev_GetDeviceAsyncPort,
	.USBDeviceOpen = dev_USBDeviceOpen,
	.USBDeviceClose = dev_USBDeviceClose,
	.GetDeviceClass = dev_GetDeviceClass,
	.GetDeviceSubClass = dev_GetDeviceSubClass,
	.GetDeviceProtocol = dev_GetDeviceProtocol,
	.GetDeviceVendor = dev_GetDeviceVendor,
	.GetDeviceProduct = dev_GetDeviceProduct,
	.GetDeviceReleaseNumber = dev_GetDeviceReleaseNumber,
	.GetDeviceAddress = dev_GetDeviceAddress,
	.GetDeviceBusPowerAvailable = dev_GetDeviceBusPowerAvailable,
	.GetDeviceSpeed = dev_GetDeviceSpeed,
	.GetNumberOfConfigurations = dev_GetNumberOfConfigurations,
	.GetLocationID = dev_GetLocationID,
	.GetConfigurationDescriptorPtr = dev_GetConfigurationDescriptorPtr,
	.GetConfiguration = dev_GetConfiguration,
	.SetConfiguration = dev_SetConfiguration,
	.GetBusFrameNumber = dev_GetBusFrameNumber,
	.ResetDevice = dev_ResetDevice,
	.DeviceRequest = dev_DeviceRequest,
	.DeviceRequestAsync = dev_DeviceRequestAsync,
	.CreateInterfaceIterator = dev_CreateInterfaceIterator,
	.USBDeviceOpenSeize = dev_USBDeviceOpenSeize,
	.DeviceRequestTO = dev_DeviceRequestTO,
	.DeviceRequestAsyncTO = dev_DeviceRequestAsyncTO,
	.USBDeviceSuspend = dev_USBDeviceSuspend,
	.USBDeviceAbortPipeZero = dev_USBDeviceAbortPipeZero,
	.USBGetManufacturerStringIndex = dev_USBGetManufacturerStringIndex,
	.USBGetProductStringIndex = dev_USBGetProductStringIndex,
	.USBGetSerialNumberStringIndex = dev_USBGetSerialNumberStringIndex,
	.USBDeviceReEnumerate = dev_USBDeviceReEnumerate,
	.GetBusMicroFrameNumber = dev_GetBusMicroFrameNumber,
	.GetIOUSBLibVersion = dev_GetIOUSBLibVersion,
	.GetBusFrameNumberWithTime = dev_GetBusFrameNumber,
	.GetUSBDeviceInformation = dev_GetUSBDeviceInformation,
	.RequestExtraPower = dev_RequestExtraPower,
	.ReturnExtraPower = dev_ReturnExtraPower,
	.GetExtraPowerAllocated = dev_GetExtraPowerAllocated,
	.GetBandwidthAvailableForDevice = dev_GetBandwidthAvailableForDevice,
	.SetConfigurationV2 = dev_SetConfigurationV2,
	.RegisterForNotification = dev_RegisterForNotification,
	.UnregisterNotification = dev_UnregisterNotification,
	.AcknowledgeNotification = dev_AcknowledgeNotification,
	.GetDeviceAsyncNotificationPort = dev_GetDeviceAsyncNotificationPort,
};

void *USBLibDeviceCreate(void)
{
	USBLibDevice *d = calloc(1, sizeof(*d));
	if (!d)
		return NULL;
	d->plugIn = &plugin_vtable;
	d->interface = &device_vtable;
	d->references = 1;
	return &d->plugIn;
}
