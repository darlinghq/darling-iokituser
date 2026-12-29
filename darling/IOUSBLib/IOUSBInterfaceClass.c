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
 * IOUSBInterfaceInterface942 for an IOUSBHostInterface of iokitd. Opening
 * the interface claims it on the host (usbfs); an interface a kernel driver
 * is bound to stays the driver's (kIOReturnExclusiveAccess), as one an
 * in-kernel driver has open does on macOS. Pipe 0 is the default control
 * pipe, pipes 1 to bNumEndpoints the endpoints of the alternate setting in
 * use, in the order of their descriptors.
 *
 * Not available on the host: isochronous transfers, streams, bus frame
 * numbers, bandwidth, and notifications through a Mach port.
 */

#include "IOUSBLibPrivate.h"

#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static USBLibInterface *from_plugin(void *self)
{
	return USBLIB_CONTAINER(self, USBLibInterface, plugIn);
}

static USBLibInterface *from_interface(void *self)
{
	return USBLIB_CONTAINER(self, USBLibInterface, interface);
}

/* --- IUnknown ------------------------------------------------------------ */

static bool is_interface_interface(CFUUIDRef uuid)
{
	return CFEqual(uuid, kIOUSBInterfaceInterfaceID) || CFEqual(uuid, kIOUSBInterfaceInterfaceID182)
		|| CFEqual(uuid, kIOUSBInterfaceInterfaceID183) || CFEqual(uuid, kIOUSBInterfaceInterfaceID190)
		|| CFEqual(uuid, kIOUSBInterfaceInterfaceID192) || CFEqual(uuid, kIOUSBInterfaceInterfaceID197)
		|| CFEqual(uuid, kIOUSBInterfaceInterfaceID220) || CFEqual(uuid, kIOUSBInterfaceInterfaceID245)
		|| CFEqual(uuid, kIOUSBInterfaceInterfaceID300) || CFEqual(uuid, kIOUSBInterfaceInterfaceID400)
		|| CFEqual(uuid, kIOUSBInterfaceInterfaceID500) || CFEqual(uuid, kIOUSBInterfaceInterfaceID550)
		|| CFEqual(uuid, kIOUSBInterfaceInterfaceID650) || CFEqual(uuid, kIOUSBInterfaceInterfaceID700)
		|| CFEqual(uuid, kIOUSBInterfaceInterfaceID800) || CFEqual(uuid, kIOUSBInterfaceInterfaceID942);
}

/* Forgets the stalls of the setting in use, whose endpoints are being reset */
static void clear_stalls(USBLibInterface *i)
{
	for (int n = 0; n < i->current.bNumEndpoints; n++)
		USBLibClearStalled(i->connection, i->current.endpoints[n].bEndpointAddress);
}

static ULONG interface_AddRef(USBLibInterface *i)
{
	return __atomic_add_fetch(&i->references, 1, __ATOMIC_RELAXED);
}

static ULONG interface_Release(USBLibInterface *i)
{
	ULONG left = __atomic_sub_fetch(&i->references, 1, __ATOMIC_ACQ_REL);
	if (left)
		return left;

	if (i->connection) {
		USBLibAbortOwner(i->connection, i);
		if (i->open) {
			USBLibUnclaim(i->connection, i->current.bInterfaceNumber, i);
			clear_stalls(i);
		}
	}
	USBLibConnectionRelease(i->connection);
	USBLibEventSourceClose(i->events);
	if (i->service)
		IOObjectRelease(i->service);
	if (i->device)
		IOObjectRelease(i->device);
	HostUSBClearDevice(&i->host);
	free(i);
	return 0;
}

static HRESULT interface_QueryInterface(USBLibInterface *i, REFIID iid, LPVOID *ppv)
{
	CFUUIDRef uuid = CFUUIDCreateFromUUIDBytes(NULL, iid);
	HRESULT result = S_OK;
	if (CFEqual(uuid, IUnknownUUID) || CFEqual(uuid, kIOCFPlugInInterfaceID))
		*ppv = &i->plugIn;
	else if (is_interface_interface(uuid))
		*ppv = &i->interface;
	else {
		*ppv = NULL;
		result = E_NOINTERFACE;
	}
	CFRelease(uuid);
	if (result == S_OK)
		interface_AddRef(i);
	return result;
}

static HRESULT plugin_QueryInterface(void *self, REFIID iid, LPVOID *ppv)
{
	return interface_QueryInterface(from_plugin(self), iid, ppv);
}

static ULONG plugin_AddRef(void *self)
{
	return interface_AddRef(from_plugin(self));
}

static ULONG plugin_Release(void *self)
{
	return interface_Release(from_plugin(self));
}

static HRESULT if_QueryInterface(void *self, REFIID iid, LPVOID *ppv)
{
	return interface_QueryInterface(from_interface(self), iid, ppv);
}

static ULONG if_AddRef(void *self)
{
	return interface_AddRef(from_interface(self));
}

static ULONG if_Release(void *self)
{
	return interface_Release(from_interface(self));
}

/* --- descriptors --------------------------------------------------------- */

/* The interfaces and alternate settings of the configuration; free() them */
static HostUSBInterface *interfaces_of(USBLibInterface *i, int *count)
{
	size_t length;
	*count = 0;
	const uint8_t *configuration = HostUSBConfigurationByValue(&i->host, i->configuration, &length);
	if (!configuration)
		return NULL;
	return HostUSBCopyInterfaces(configuration, length, count);
}

static bool find_setting(USBLibInterface *i, uint8_t alternate, HostUSBInterface *found)
{
	int count;
	HostUSBInterface *interfaces = interfaces_of(i, &count);
	bool result = false;
	for (int n = 0; n < count && !result; n++) {
		if (interfaces[n].bInterfaceNumber == i->current.bInterfaceNumber
				&& interfaces[n].bAlternateSetting == alternate) {
			*found = interfaces[n];
			result = true;
		}
	}
	free(interfaces);
	return result;
}

/* The endpoint of a pipe other than pipe 0 */
static const HostUSBEndpoint *pipe_endpoint(USBLibInterface *i, UInt8 pipe)
{
	if (pipe == 0 || pipe > i->current.bNumEndpoints || pipe > HOSTUSB_MAX_ENDPOINTS)
		return NULL;
	return &i->current.endpoints[pipe - 1];
}

/* --- IOCFPlugInInterface ------------------------------------------------- */

static IOReturn plugin_Probe(void *self, CFDictionaryRef table, io_service_t service, SInt32 *order)
{
	(void) self;
	(void) table;
	(void) order;
	return IOObjectConformsTo(service, "IOUSBHostInterface") ? kIOReturnSuccess : kIOReturnBadArgument;
}

static IOReturn plugin_Start(void *self, CFDictionaryRef table, io_service_t service)
{
	USBLibInterface *i = from_plugin(self);
	(void) table;

	uint32_t number, configuration, location, address, speed = 0;
	if (!USBLibReadNumber(service, CFSTR(kUSBHostMatchingPropertyInterfaceNumber), &number)
			|| !USBLibReadNumber(service, CFSTR(kUSBHostMatchingPropertyConfigurationValue), &configuration)
			|| !USBLibReadNumber(service, CFSTR("locationID"), &location))
		return kIOReturnNoDevice;

	io_service_t device;
	if (IORegistryEntryGetParentEntry(service, kIOServicePlane, &device) != KERN_SUCCESS)
		return kIOReturnNoDevice;
	if (!USBLibReadNumber(device, CFSTR(kUSBHostDevicePropertyAddress), &address)
			&& !USBLibReadNumber(device, CFSTR("USB Address"), &address)) {
		IOObjectRelease(device);
		return kIOReturnNoDevice;
	}
	USBLibReadNumber(device, CFSTR(kUSBDevicePropertySpeed), &speed);

	int busnum = (int) (location >> 24);
	if (HostUSBReadAddress(busnum, (int) address, &i->host) < 0) {
		IOReturn result = errno == ENOENT ? kIOReturnNoDevice : USBLibErrnoToIOReturn(errno);
		IOObjectRelease(device);
		return result;
	}
	i->configuration = (uint8_t) configuration;
	i->current.bInterfaceNumber = (uint8_t) number;
	if (!find_setting(i, 0, &i->current)) {
		HostUSBClearDevice(&i->host);
		IOObjectRelease(device);
		return kIOUSBInterfaceNotFound;
	}

	i->connection = USBLibConnectionGet(busnum, (int) address);
	if (!i->connection) {
		HostUSBClearDevice(&i->host);
		IOObjectRelease(device);
		return kIOReturnNoMemory;
	}
	i->locationID = location;
	i->speed = (uint8_t) speed;
	i->device = device;
	IOObjectRetain(service);
	i->service = service;
	return kIOReturnSuccess;
}

static IOReturn plugin_Stop(void *self)
{
	(void) self;
	return kIOReturnSuccess;
}

/* --- IOUSBInterfaceInterface942 ------------------------------------------ */

static IOReturn if_CreateInterfaceAsyncEventSource(void *self, CFRunLoopSourceRef *source)
{
	return USBLibCreateEventSource(&from_interface(self)->events, source);
}

static CFRunLoopSourceRef if_GetInterfaceAsyncEventSource(void *self)
{
	return USBLibEventSourceGetRunLoopSource(from_interface(self)->events);
}

static IOReturn if_CreateInterfaceAsyncPort(void *self, mach_port_t *port)
{
	(void) self;
	*port = MACH_PORT_NULL;
	return kIOReturnUnsupported;
}

static mach_port_t if_GetInterfaceAsyncPort(void *self)
{
	(void) self;
	return MACH_PORT_NULL;
}

static IOReturn if_USBInterfaceOpen(void *self)
{
	USBLibInterface *i = from_interface(self);
	if (i->open)
		return kIOReturnSuccess;
	IOReturn result = USBLibClaim(i->connection, i->current.bInterfaceNumber, i);
	if (result != kIOReturnSuccess)
		return result;
	i->open = true;
	return kIOReturnSuccess;
}

static IOReturn if_USBInterfaceOpenSeize(void *self)
{
	/* What another process or a kernel driver has is not taken over */
	return if_USBInterfaceOpen(self);
}

static IOReturn if_USBInterfaceClose(void *self)
{
	USBLibInterface *i = from_interface(self);
	if (!i->open)
		return kIOReturnNotOpen;
	/* Only what this interface object started */
	USBLibAbortOwner(i->connection, i);
	USBLibUnclaim(i->connection, i->current.bInterfaceNumber, i);
	i->open = false;
	/* Letting go of an interface puts it back to its first setting */
	clear_stalls(i);
	find_setting(i, 0, &i->current);
	return kIOReturnSuccess;
}

#define INTERFACE_FIELD(name, type, value)				\
	static IOReturn if_##name(void *self, type *out)		\
	{								\
		USBLibInterface *i = from_interface(self);		\
		*out = (value);						\
		return kIOReturnSuccess;				\
	}

INTERFACE_FIELD(GetInterfaceClass, UInt8, i->current.bInterfaceClass)
INTERFACE_FIELD(GetInterfaceSubClass, UInt8, i->current.bInterfaceSubClass)
INTERFACE_FIELD(GetInterfaceProtocol, UInt8, i->current.bInterfaceProtocol)
INTERFACE_FIELD(GetDeviceVendor, UInt16, i->host.idVendor)
INTERFACE_FIELD(GetDeviceProduct, UInt16, i->host.idProduct)
INTERFACE_FIELD(GetDeviceReleaseNumber, UInt16, i->host.bcdDevice)
INTERFACE_FIELD(GetConfigurationValue, UInt8, i->configuration)
INTERFACE_FIELD(GetInterfaceNumber, UInt8, i->current.bInterfaceNumber)
INTERFACE_FIELD(GetAlternateSetting, UInt8, i->current.bAlternateSetting)
INTERFACE_FIELD(GetNumEndpoints, UInt8, i->current.bNumEndpoints)
INTERFACE_FIELD(GetLocationID, UInt32, i->locationID)
INTERFACE_FIELD(USBInterfaceGetStringIndex, UInt8, i->current.iInterface)

static IOReturn if_GetDevice(void *self, io_service_t *device)
{
	USBLibInterface *i = from_interface(self);
	IOObjectRetain(i->device);
	*device = i->device;
	return kIOReturnSuccess;
}

static IOReturn if_SetAlternateInterface(void *self, UInt8 alternate)
{
	USBLibInterface *i = from_interface(self);
	if (!i->open)
		return kIOReturnNotOpen;
	HostUSBInterface setting;
	if (!find_setting(i, alternate, &setting))
		return kIOUSBInterfaceNotFound;
	IOReturn result = USBLibSetAlternate(i->connection, i->current.bInterfaceNumber, alternate);
	if (result != kIOReturnSuccess)
		return result;
	clear_stalls(i);
	i->current = setting;
	clear_stalls(i);
	return kIOReturnSuccess;
}

static IOReturn if_GetBusFrameNumber(void *self, UInt64 *frame, AbsoluteTime *atTime)
{
	(void) self;
	(void) frame;
	(void) atTime;
	return kIOReturnUnsupported;
}

/* The host has one timeout per request: the completion timeout when there is one */
static uint32_t timeout_of(UInt32 noData, UInt32 completion)
{
	return completion ? completion : noData;
}

static int request_interface(USBLibInterface *i, const IOUSBDevRequest *request)
{
	return USBLibRequestInterface(&i->host, i->configuration, request);
}

static IOReturn control(USBLibInterface *i, UInt8 pipe, IOUSBDevRequest *request, uint32_t timeout)
{
	if (pipe != 0)
		return kIOUSBUnknownPipeErr;
	if (request->wLength && !request->pData)
		return kIOReturnBadArgument;
	uint32_t done = 0;
	IOReturn result = USBLibControl(i->connection, request, request_interface(i, request), timeout, i, &done);
	request->wLenDone = done;
	return result;
}

static IOReturn if_ControlRequest(void *self, UInt8 pipe, IOUSBDevRequest *request)
{
	return control(from_interface(self), pipe, request, kUSBDefaultControlNoDataTimeoutMS);
}

static IOReturn if_ControlRequestTO(void *self, UInt8 pipe, IOUSBDevRequestTO *request)
{
	IOUSBDevRequest plain = {
		.bmRequestType = request->bmRequestType,
		.bRequest = request->bRequest,
		.wValue = request->wValue,
		.wIndex = request->wIndex,
		.wLength = request->wLength,
		.pData = request->pData,
	};
	IOReturn result = control(from_interface(self), pipe, &plain,
			timeout_of(request->noDataTimeout, request->completionTimeout));
	request->wLenDone = plain.wLenDone;
	return result;
}

static IOReturn control_async(USBLibInterface *i, UInt8 pipe, IOUSBDevRequest *request, uint32_t timeout,
		IOAsyncCallback1 callback, void *refcon)
{
	if (pipe != 0)
		return kIOUSBUnknownPipeErr;
	if (request->wLength && !request->pData)
		return kIOReturnBadArgument;
	return USBLibControlAsync(i->connection, request, request_interface(i, request), timeout, i, i->events,
			callback, refcon);
}

static IOReturn if_ControlRequestAsync(void *self, UInt8 pipe, IOUSBDevRequest *request, IOAsyncCallback1 callback,
		void *refcon)
{
	return control_async(from_interface(self), pipe, request, kUSBDefaultControlNoDataTimeoutMS, callback, refcon);
}

static IOReturn if_ControlRequestAsyncTO(void *self, UInt8 pipe, IOUSBDevRequestTO *request,
		IOAsyncCallback1 callback, void *refcon)
{
	IOUSBDevRequest plain = {
		.bmRequestType = request->bmRequestType,
		.bRequest = request->bRequest,
		.wValue = request->wValue,
		.wIndex = request->wIndex,
		.wLength = request->wLength,
		.pData = request->pData,
	};
	return control_async(from_interface(self), pipe, &plain,
			timeout_of(request->noDataTimeout, request->completionTimeout), callback, refcon);
}

/* How many extra packets an endpoint moves in a (micro)frame: bits 11 and 12 of
 * wMaxPacketSize at high speed, the companion descriptor's Mult at SuperSpeed */
static uint8_t mult_of(const HostUSBEndpoint *endpoint, uint8_t speed)
{
	uint8_t type = endpoint->bmAttributes & 0x03;
	if (speed >= kUSBDeviceSpeedSuper) {
		/* 2 is the most there is */
		uint8_t mult = type == kUSBIsoc ? endpoint->companionAttributes & 0x03 : 0;
		return mult > 2 ? 2 : mult;
	}
	if (speed == kUSBDeviceSpeedHigh && (type == kUSBIsoc || type == kUSBInterrupt))
		return (endpoint->wMaxPacketSize >> 11) & 0x03;
	return 0;
}

/* The properties as the descriptors have them, wMaxPacketSize without mult and burst */
static void fill_properties(const HostUSBEndpoint *endpoint, uint8_t alternate, uint8_t speed,
		IOUSBEndpointProperties *properties)
{
	uint8_t type = endpoint->bmAttributes & 0x03;
	properties->bVersion = kUSBEndpointPropertiesVersion3;
	properties->bAlternateSetting = alternate;
	properties->bDirection = (endpoint->bEndpointAddress & 0x80) ? kUSBIn : kUSBOut;
	properties->bEndpointNumber = endpoint->bEndpointAddress & 0x0f;
	properties->bTransferType = type;
	properties->bUsageType = (endpoint->bmAttributes >> 4) & 0x03;
	properties->bSyncType = (endpoint->bmAttributes >> 2) & 0x03;
	properties->bInterval = endpoint->bInterval;
	properties->wMaxPacketSize = endpoint->wMaxPacketSize & 0x07ff;
	properties->bMaxBurst = endpoint->bMaxBurst;
	properties->bMaxStreams = type == kUSBBulk ? endpoint->companionAttributes & 0x1f : 0;
	properties->bMult = mult_of(endpoint, speed);
	properties->wBytesPerInterval = 0;
	if (speed >= kUSBDeviceSpeedSuper && (type == kUSBIsoc || type == kUSBInterrupt))
		properties->wBytesPerInterval = endpoint->wBytesPerInterval;
	else if (speed == kUSBDeviceSpeedHigh && type == kUSBIsoc)
		properties->wBytesPerInterval = properties->wMaxPacketSize * (properties->bMult + 1);
}

static IOReturn if_GetPipeProperties(void *self, UInt8 pipe, UInt8 *direction, UInt8 *number, UInt8 *transferType,
		UInt16 *maxPacketSize, UInt8 *interval)
{
	USBLibInterface *i = from_interface(self);
	if (pipe == 0) {
		*direction = kUSBAnyDirn;
		*number = 0;
		*transferType = kUSBControl;
		*maxPacketSize = i->host.bMaxPacketSize0;
		*interval = 0;
		return kIOReturnSuccess;
	}
	const HostUSBEndpoint *endpoint = pipe_endpoint(i, pipe);
	if (!endpoint)
		return kIOUSBUnknownPipeErr;
	*direction = (endpoint->bEndpointAddress & 0x80) ? kUSBIn : kUSBOut;
	*number = endpoint->bEndpointAddress & 0x0f;
	*transferType = endpoint->bmAttributes & 0x03;
	*maxPacketSize = endpoint->wMaxPacketSize & 0x07ff;
	/* As IOUSBLib.h has it: with mult and burst for isochronous pipes only */
	if (*transferType == kUSBIsoc)
		*maxPacketSize *= (mult_of(endpoint, i->speed) + 1) * (endpoint->bMaxBurst + 1);
	*interval = endpoint->bInterval;
	return kIOReturnSuccess;
}

static IOReturn if_GetPipeStatus(void *self, UInt8 pipe)
{
	USBLibInterface *i = from_interface(self);
	if (!i->open)
		return kIOReturnNotOpen;
	if (pipe == 0)
		return kIOReturnSuccess;
	const HostUSBEndpoint *endpoint = pipe_endpoint(i, pipe);
	if (!endpoint)
		return kIOUSBUnknownPipeErr;
	return USBLibStalled(i->connection, endpoint->bEndpointAddress) ? kIOUSBPipeStalled : kIOReturnSuccess;
}

static IOReturn if_AbortPipe(void *self, UInt8 pipe)
{
	USBLibInterface *i = from_interface(self);
	if (!i->open)
		return kIOReturnNotOpen;
	if (pipe == 0) {
		USBLibAbort(i->connection, i, 0, kIOReturnAborted);
		return kIOReturnSuccess;
	}
	const HostUSBEndpoint *endpoint = pipe_endpoint(i, pipe);
	if (!endpoint)
		return kIOUSBUnknownPipeErr;
	USBLibAbort(i->connection, i, endpoint->bEndpointAddress, kIOReturnAborted);
	return kIOReturnSuccess;
}

/*
 * Returns what is outstanding on the pipe (kIOUSBTransactionReturned) and
 * resets the host's side of it; with bothEnds, also clears the halt on the
 * device's endpoint, which resets its data toggle too.
 */
static IOReturn clear_stall(USBLibInterface *i, UInt8 pipe, bool bothEnds)
{
	if (!i->open)
		return kIOReturnNotOpen;
	if (pipe == 0)
		return kIOReturnSuccess;
	const HostUSBEndpoint *endpoint = pipe_endpoint(i, pipe);
	if (!endpoint)
		return kIOUSBUnknownPipeErr;
	/* usbfs would claim the interface again by itself */
	if (USBLibConnectionGone(i->connection))
		return kIOReturnNoDevice;
	uint8_t address = endpoint->bEndpointAddress;
	USBLibAbort(i->connection, i, address, kIOUSBTransactionReturned);
	int fd = USBLibConnectionFD(i->connection);
	int r = bothEnds ? HostUSBClearHalt(fd, address) : HostUSBResetEndpoint(fd, address);
	if (r < 0)
		return USBLibErrnoToIOReturn(-r);
	USBLibClearStalled(i->connection, address);
	return kIOReturnSuccess;
}

static IOReturn if_ClearPipeStallBothEnds(void *self, UInt8 pipe)
{
	return clear_stall(from_interface(self), pipe, true);
}

/* IOUSBLib documents ResetPipe as ClearPipeStall */
static IOReturn if_ResetPipe(void *self, UInt8 pipe)
{
	return clear_stall(from_interface(self), pipe, false);
}

static IOReturn if_ClearPipeStall(void *self, UInt8 pipe)
{
	return clear_stall(from_interface(self), pipe, false);
}

/* timeout: whether the caller gave one, which IOUSBLib refuses for an
 * interrupt pipe */
static IOReturn pipe_check(USBLibInterface *i, UInt8 pipe, bool in, bool timeout, const HostUSBEndpoint **endpoint)
{
	*endpoint = pipe_endpoint(i, pipe);
	if (!*endpoint)
		return kIOUSBUnknownPipeErr;
	if (!i->open)
		return kIOReturnNotOpen;
	uint8_t type = (*endpoint)->bmAttributes & 0x03;
	if (type == kUSBIsoc)
		return kIOReturnUnsupported;
	if (type == kUSBControl || (((*endpoint)->bEndpointAddress & 0x80) != 0) != in)
		return kIOReturnBadArgument;
	if (timeout && type == kUSBInterrupt)
		return kIOReturnBadArgument;
	return kIOReturnSuccess;
}

static bool is_interrupt(const HostUSBEndpoint *endpoint)
{
	return (endpoint->bmAttributes & 0x03) == kUSBInterrupt;
}

static IOReturn read_pipe(USBLibInterface *i, UInt8 pipe, void *buffer, UInt32 *size, uint32_t timeout)
{
	const HostUSBEndpoint *endpoint;
	IOReturn result = pipe_check(i, pipe, true, timeout != 0, &endpoint);
	if (result != kIOReturnSuccess)
		return result;
	uint32_t done = 0;
	result = USBLibTransfer(i->connection, endpoint->bEndpointAddress, is_interrupt(endpoint), buffer, *size, timeout, i,
			&done);
	if (result == kIOReturnSuccess)
		*size = done;
	return result;
}

static IOReturn write_pipe(USBLibInterface *i, UInt8 pipe, void *buffer, UInt32 size, uint32_t timeout)
{
	const HostUSBEndpoint *endpoint;
	IOReturn result = pipe_check(i, pipe, false, timeout != 0, &endpoint);
	if (result != kIOReturnSuccess)
		return result;
	return USBLibTransfer(i->connection, endpoint->bEndpointAddress, is_interrupt(endpoint), buffer, size, timeout, i,
			NULL);
}

static IOReturn pipe_async(USBLibInterface *i, UInt8 pipe, bool in, void *buffer, UInt32 size, uint32_t timeout,
		IOAsyncCallback1 callback, void *refcon)
{
	const HostUSBEndpoint *endpoint;
	IOReturn result = pipe_check(i, pipe, in, timeout != 0, &endpoint);
	if (result != kIOReturnSuccess)
		return result;
	return USBLibTransferAsync(i->connection, endpoint->bEndpointAddress, is_interrupt(endpoint), buffer, size,
			timeout, i, i->events, callback, refcon);
}

static IOReturn if_ReadPipe(void *self, UInt8 pipe, void *buffer, UInt32 *size)
{
	return read_pipe(from_interface(self), pipe, buffer, size, 0);
}

static IOReturn if_WritePipe(void *self, UInt8 pipe, void *buffer, UInt32 size)
{
	return write_pipe(from_interface(self), pipe, buffer, size, 0);
}

static IOReturn if_ReadPipeTO(void *self, UInt8 pipe, void *buffer, UInt32 *size, UInt32 noData, UInt32 completion)
{
	return read_pipe(from_interface(self), pipe, buffer, size, timeout_of(noData, completion));
}

static IOReturn if_WritePipeTO(void *self, UInt8 pipe, void *buffer, UInt32 size, UInt32 noData, UInt32 completion)
{
	return write_pipe(from_interface(self), pipe, buffer, size, timeout_of(noData, completion));
}

static IOReturn if_ReadPipeAsync(void *self, UInt8 pipe, void *buffer, UInt32 size, IOAsyncCallback1 callback,
		void *refcon)
{
	return pipe_async(from_interface(self), pipe, true, buffer, size, 0, callback, refcon);
}

static IOReturn if_WritePipeAsync(void *self, UInt8 pipe, void *buffer, UInt32 size, IOAsyncCallback1 callback,
		void *refcon)
{
	return pipe_async(from_interface(self), pipe, false, buffer, size, 0, callback, refcon);
}

static IOReturn if_ReadPipeAsyncTO(void *self, UInt8 pipe, void *buffer, UInt32 size, UInt32 noData,
		UInt32 completion, IOAsyncCallback1 callback, void *refcon)
{
	return pipe_async(from_interface(self), pipe, true, buffer, size, timeout_of(noData, completion), callback,
			refcon);
}

static IOReturn if_WritePipeAsyncTO(void *self, UInt8 pipe, void *buffer, UInt32 size, UInt32 noData,
		UInt32 completion, IOAsyncCallback1 callback, void *refcon)
{
	return pipe_async(from_interface(self), pipe, false, buffer, size, timeout_of(noData, completion), callback,
			refcon);
}

static IOReturn if_IsochPipeAsync(void *self, UInt8 pipe, void *buffer, UInt64 frameStart, UInt32 numFrames,
		IOUSBIsocFrame *frames, IOAsyncCallback1 callback, void *refcon)
{
	(void) self;
	(void) pipe;
	(void) buffer;
	(void) frameStart;
	(void) numFrames;
	(void) frames;
	(void) callback;
	(void) refcon;
	return kIOReturnUnsupported;
}

static IOReturn if_LowLatencyIsochPipeAsync(void *self, UInt8 pipe, void *buffer, UInt64 frameStart,
		UInt32 numFrames, UInt32 updateFrequency, IOUSBLowLatencyIsocFrame *frames, IOAsyncCallback1 callback,
		void *refcon)
{
	(void) self;
	(void) pipe;
	(void) buffer;
	(void) frameStart;
	(void) numFrames;
	(void) updateFrequency;
	(void) frames;
	(void) callback;
	(void) refcon;
	return kIOReturnUnsupported;
}

static IOReturn if_LowLatencyCreateBuffer(void *self, void **buffer, IOByteCount size, UInt32 type)
{
	(void) self;
	(void) size;
	(void) type;
	*buffer = NULL;
	return kIOReturnUnsupported;
}

static IOReturn if_LowLatencyDestroyBuffer(void *self, void *buffer)
{
	(void) self;
	(void) buffer;
	return kIOReturnUnsupported;
}

static IOReturn if_SetPipePolicy(void *self, UInt8 pipe, UInt16 maxPacketSize, UInt8 maxInterval)
{
	(void) self;
	(void) pipe;
	(void) maxPacketSize;
	(void) maxInterval;
	/* Only isochronous and interrupt bandwidth is reserved this way */
	return kIOReturnUnsupported;
}

static IOReturn if_GetBandwidthAvailable(void *self, UInt32 *bandwidth)
{
	(void) self;
	(void) bandwidth;
	return kIOReturnUnsupported;
}

static IOReturn if_GetEndpointProperties(void *self, UInt8 alternate, UInt8 number, UInt8 direction,
		UInt8 *transferType, UInt16 *maxPacketSize, UInt8 *interval)
{
	USBLibInterface *i = from_interface(self);
	HostUSBInterface setting;
	if (!find_setting(i, alternate, &setting))
		return kIOUSBInterfaceNotFound;
	for (int n = 0; n < setting.bNumEndpoints && n < HOSTUSB_MAX_ENDPOINTS; n++) {
		const HostUSBEndpoint *endpoint = &setting.endpoints[n];
		UInt8 dir = (endpoint->bEndpointAddress & 0x80) ? kUSBIn : kUSBOut;
		if ((endpoint->bEndpointAddress & 0x0f) != number || (direction != kUSBAnyDirn && dir != direction))
			continue;
		*transferType = endpoint->bmAttributes & 0x03;
		*maxPacketSize = endpoint->wMaxPacketSize & 0x07ff;
		*interval = endpoint->bInterval;
		return kIOReturnSuccess;
	}
	return kIOUSBEndpointNotFound;
}

static IOReturn if_GetFrameListTime(void *self, UInt32 *microseconds)
{
	return USBLibMicrosecondsInFrame(from_interface(self)->speed, microseconds);
}

static IOReturn if_GetIOUSBLibVersion(void *self, NumVersion *ioUSBLibVersion, NumVersion *usbFamilyVersion)
{
	(void) self;
	USBLibVersion(ioUSBLibVersion, usbFamilyVersion);
	return kIOReturnSuccess;
}

static IOUSBDescriptorHeader *if_FindNextAssociatedDescriptor(void *self, const void *current, UInt8 type)
{
	USBLibInterface *i = from_interface(self);
	const uint8_t *start = i->current.descriptor;
	const uint8_t *end = start + i->current.descriptorLength;
	if (!start || i->current.descriptorLength < 2)
		return NULL;

	/* The interface descriptor itself is not one of its associated descriptors */
	const uint8_t *p = start;
	if (current) {
		const uint8_t *c = current;
		if (c < start || c + 2 > end || c[0] < 2)
			return NULL;
		p = c;
	}
	for (p += p[0]; p + 2 <= end && p[0] >= 2 && p + p[0] <= end; p += p[0]) {
		if (type == kUSBAnyDesc || p[1] == type)
			return (IOUSBDescriptorHeader *) p;
	}
	return NULL;
}

static IOUSBDescriptorHeader *if_FindNextAltInterface(void *self, const void *current, IOUSBFindInterfaceRequest *request)
{
	USBLibInterface *i = from_interface(self);
	int count;
	HostUSBInterface *interfaces = interfaces_of(i, &count);
	const uint8_t *result = NULL;
	bool past = (current == NULL);
	for (int n = 0; n < count; n++) {
		const HostUSBInterface *s = &interfaces[n];
		if (s->bInterfaceNumber != i->current.bInterfaceNumber)
			continue;
		if (!past) {
			past = (s->descriptor == current);
			continue;
		}
		if ((request->bInterfaceClass == kIOUSBFindInterfaceDontCare || request->bInterfaceClass == s->bInterfaceClass)
				&& (request->bInterfaceSubClass == kIOUSBFindInterfaceDontCare
					|| request->bInterfaceSubClass == s->bInterfaceSubClass)
				&& (request->bInterfaceProtocol == kIOUSBFindInterfaceDontCare
					|| request->bInterfaceProtocol == s->bInterfaceProtocol)
				&& (request->bAlternateSetting == kIOUSBFindInterfaceDontCare
					|| request->bAlternateSetting == s->bAlternateSetting)) {
			result = s->descriptor;
			/* IOUSBLib.h: the request is updated with what was found */
			request->bInterfaceClass = s->bInterfaceClass;
			request->bInterfaceSubClass = s->bInterfaceSubClass;
			request->bInterfaceProtocol = s->bInterfaceProtocol;
			request->bAlternateSetting = s->bAlternateSetting;
			break;
		}
	}
	free(interfaces);
	return (IOUSBDescriptorHeader *) result;
}

/* Idle policies are power hints; the host manages the device's power */
static IOReturn if_SetDeviceIdlePolicy(void *self, UInt32 deviceIdleTimeout)
{
	(void) self;
	(void) deviceIdleTimeout;
	return kIOReturnSuccess;
}

static IOReturn if_SetPipeIdlePolicy(void *self, UInt8 pipe, UInt32 ioIdleTimeout)
{
	(void) self;
	(void) pipe;
	(void) ioIdleTimeout;
	return kIOReturnSuccess;
}

static IOReturn if_GetPipePropertiesV3(void *self, UInt8 pipe, IOUSBEndpointProperties *properties)
{
	USBLibInterface *i = from_interface(self);
	if (!i->open)
		return kIOReturnNotOpen;
	const HostUSBEndpoint *endpoint = pipe_endpoint(i, pipe);
	if (!endpoint)
		return kIOUSBUnknownPipeErr;
	fill_properties(endpoint, i->current.bAlternateSetting, i->speed, properties);
	/* For a pipe the size includes mult and burst, and the streams are those the
	 * pipe can use, which is none here */
	properties->wMaxPacketSize *= (properties->bMult + 1) * (properties->bMaxBurst + 1);
	properties->bMaxStreams = 0;
	return kIOReturnSuccess;
}

static IOReturn if_GetPipePropertiesV2(void *self, UInt8 pipe, UInt8 *direction, UInt8 *number, UInt8 *transferType,
		UInt16 *maxPacketSize, UInt8 *interval, UInt8 *maxBurst, UInt8 *mult, UInt16 *bytesPerInterval)
{
	IOReturn result = if_GetPipeProperties(self, pipe, direction, number, transferType, maxPacketSize, interval);
	if (result != kIOReturnSuccess)
		return result;
	USBLibInterface *i = from_interface(self);
	const HostUSBEndpoint *endpoint = pipe_endpoint(i, pipe);
	IOUSBEndpointProperties properties = { 0 };
	if (endpoint)
		fill_properties(endpoint, i->current.bAlternateSetting, i->speed, &properties);
	*maxBurst = properties.bMaxBurst;
	*mult = properties.bMult;
	*bytesPerInterval = properties.wBytesPerInterval;
	return kIOReturnSuccess;
}

static IOReturn if_GetEndpointPropertiesV3(void *self, IOUSBEndpointProperties *properties)
{
	USBLibInterface *i = from_interface(self);
	HostUSBInterface setting;
	if (!find_setting(i, properties->bAlternateSetting, &setting))
		return kIOUSBInterfaceNotFound;
	for (int n = 0; n < setting.bNumEndpoints && n < HOSTUSB_MAX_ENDPOINTS; n++) {
		const HostUSBEndpoint *endpoint = &setting.endpoints[n];
		UInt8 dir = (endpoint->bEndpointAddress & 0x80) ? kUSBIn : kUSBOut;
		if ((endpoint->bEndpointAddress & 0x0f) == properties->bEndpointNumber
				&& (properties->bDirection == kUSBAnyDirn || dir == properties->bDirection)) {
			fill_properties(endpoint, setting.bAlternateSetting, i->speed, properties);
			return kIOReturnSuccess;
		}
	}
	return kIOUSBEndpointNotFound;
}

static IOReturn if_SupportsStreams(void *self, UInt8 pipe, UInt32 *supportsStreams)
{
	(void) self;
	(void) pipe;
	*supportsStreams = 0;
	return kIOReturnSuccess;
}

static IOReturn if_CreateStreams(void *self, UInt8 pipe, UInt32 streamID)
{
	(void) self;
	(void) pipe;
	(void) streamID;
	return kIOReturnUnsupported;
}

static IOReturn if_GetConfiguredStreams(void *self, UInt8 pipe, UInt32 *configuredStreams)
{
	(void) self;
	(void) pipe;
	*configuredStreams = 0;
	return kIOReturnSuccess;
}

static IOReturn if_ReadStreamsPipeTO(void *self, UInt8 pipe, UInt32 streamID, void *buffer, UInt32 *size,
		UInt32 noData, UInt32 completion)
{
	(void) self;
	(void) pipe;
	(void) streamID;
	(void) buffer;
	(void) size;
	(void) noData;
	(void) completion;
	return kIOReturnUnsupported;
}

static IOReturn if_WriteStreamsPipeTO(void *self, UInt8 pipe, UInt32 streamID, void *buffer, UInt32 size,
		UInt32 noData, UInt32 completion)
{
	(void) self;
	(void) pipe;
	(void) streamID;
	(void) buffer;
	(void) size;
	(void) noData;
	(void) completion;
	return kIOReturnUnsupported;
}

static IOReturn if_StreamsPipeAsyncTO(void *self, UInt8 pipe, UInt32 streamID, void *buffer, UInt32 size,
		UInt32 noData, UInt32 completion, IOAsyncCallback1 callback, void *refcon)
{
	(void) self;
	(void) pipe;
	(void) streamID;
	(void) buffer;
	(void) size;
	(void) noData;
	(void) completion;
	(void) callback;
	(void) refcon;
	return kIOReturnUnsupported;
}

static IOReturn if_AbortStreamsPipe(void *self, UInt8 pipe, UInt32 streamID)
{
	(void) self;
	(void) pipe;
	(void) streamID;
	return kIOReturnUnsupported;
}

static IOReturn if_RegisterForNotification(void *self, UInt64 mask, IOAsyncCallback2 callback, void *refcon,
		UInt64 *token)
{
	(void) self;
	(void) mask;
	(void) callback;
	(void) refcon;
	(void) token;
	return kIOReturnUnsupported;
}

static IOReturn if_UnregisterNotification(void *self, UInt64 token)
{
	(void) self;
	(void) token;
	return kIOReturnUnsupported;
}

static IOReturn if_AcknowledgeNotification(void *self, UInt64 token)
{
	(void) self;
	(void) token;
	return kIOReturnUnsupported;
}

static IOReturn if_RegisterDriver(void *self)
{
	/* The interface is already published; there is nothing to match against it */
	(void) self;
	return kIOReturnSuccess;
}

/* Notifications through a port are not available */
static IONotificationPortRef if_GetInterfaceAsyncNotificationPort(void *self)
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

static IOUSBInterfaceInterface942 interface_vtable = {
	.QueryInterface = if_QueryInterface,
	.AddRef = if_AddRef,
	.Release = if_Release,
	.CreateInterfaceAsyncEventSource = if_CreateInterfaceAsyncEventSource,
	.GetInterfaceAsyncEventSource = if_GetInterfaceAsyncEventSource,
	.CreateInterfaceAsyncPort = if_CreateInterfaceAsyncPort,
	.GetInterfaceAsyncPort = if_GetInterfaceAsyncPort,
	.USBInterfaceOpen = if_USBInterfaceOpen,
	.USBInterfaceClose = if_USBInterfaceClose,
	.GetInterfaceClass = if_GetInterfaceClass,
	.GetInterfaceSubClass = if_GetInterfaceSubClass,
	.GetInterfaceProtocol = if_GetInterfaceProtocol,
	.GetDeviceVendor = if_GetDeviceVendor,
	.GetDeviceProduct = if_GetDeviceProduct,
	.GetDeviceReleaseNumber = if_GetDeviceReleaseNumber,
	.GetConfigurationValue = if_GetConfigurationValue,
	.GetInterfaceNumber = if_GetInterfaceNumber,
	.GetAlternateSetting = if_GetAlternateSetting,
	.GetNumEndpoints = if_GetNumEndpoints,
	.GetLocationID = if_GetLocationID,
	.GetDevice = if_GetDevice,
	.SetAlternateInterface = if_SetAlternateInterface,
	.GetBusFrameNumber = if_GetBusFrameNumber,
	.ControlRequest = if_ControlRequest,
	.ControlRequestAsync = if_ControlRequestAsync,
	.GetPipeProperties = if_GetPipeProperties,
	.GetPipeStatus = if_GetPipeStatus,
	.AbortPipe = if_AbortPipe,
	.ResetPipe = if_ResetPipe,
	.ClearPipeStall = if_ClearPipeStall,
	.ReadPipe = if_ReadPipe,
	.WritePipe = if_WritePipe,
	.ReadPipeAsync = if_ReadPipeAsync,
	.WritePipeAsync = if_WritePipeAsync,
	.ReadIsochPipeAsync = if_IsochPipeAsync,
	.WriteIsochPipeAsync = if_IsochPipeAsync,
	.ControlRequestTO = if_ControlRequestTO,
	.ControlRequestAsyncTO = if_ControlRequestAsyncTO,
	.ReadPipeTO = if_ReadPipeTO,
	.WritePipeTO = if_WritePipeTO,
	.ReadPipeAsyncTO = if_ReadPipeAsyncTO,
	.WritePipeAsyncTO = if_WritePipeAsyncTO,
	.USBInterfaceGetStringIndex = if_USBInterfaceGetStringIndex,
	.USBInterfaceOpenSeize = if_USBInterfaceOpenSeize,
	.ClearPipeStallBothEnds = if_ClearPipeStallBothEnds,
	.SetPipePolicy = if_SetPipePolicy,
	.GetBandwidthAvailable = if_GetBandwidthAvailable,
	.GetEndpointProperties = if_GetEndpointProperties,
	.LowLatencyReadIsochPipeAsync = if_LowLatencyIsochPipeAsync,
	.LowLatencyWriteIsochPipeAsync = if_LowLatencyIsochPipeAsync,
	.LowLatencyCreateBuffer = if_LowLatencyCreateBuffer,
	.LowLatencyDestroyBuffer = if_LowLatencyDestroyBuffer,
	.GetBusMicroFrameNumber = if_GetBusFrameNumber,
	.GetFrameListTime = if_GetFrameListTime,
	.GetIOUSBLibVersion = if_GetIOUSBLibVersion,
	.FindNextAssociatedDescriptor = if_FindNextAssociatedDescriptor,
	.FindNextAltInterface = if_FindNextAltInterface,
	.GetBusFrameNumberWithTime = if_GetBusFrameNumber,
	.GetPipePropertiesV2 = if_GetPipePropertiesV2,
	.GetPipePropertiesV3 = if_GetPipePropertiesV3,
	.GetEndpointPropertiesV3 = if_GetEndpointPropertiesV3,
	.SupportsStreams = if_SupportsStreams,
	.CreateStreams = if_CreateStreams,
	.GetConfiguredStreams = if_GetConfiguredStreams,
	.ReadStreamsPipeTO = if_ReadStreamsPipeTO,
	.WriteStreamsPipeTO = if_WriteStreamsPipeTO,
	.ReadStreamsPipeAsyncTO = if_StreamsPipeAsyncTO,
	.WriteStreamsPipeAsyncTO = if_StreamsPipeAsyncTO,
	.AbortStreamsPipe = if_AbortStreamsPipe,
	.RegisterForNotification = if_RegisterForNotification,
	.UnregisterNotification = if_UnregisterNotification,
	.AcknowledgeNotification = if_AcknowledgeNotification,
	.RegisterDriver = if_RegisterDriver,
	.SetDeviceIdlePolicy = if_SetDeviceIdlePolicy,
	.SetPipeIdlePolicy = if_SetPipeIdlePolicy,
	.GetInterfaceAsyncNotificationPort = if_GetInterfaceAsyncNotificationPort,
};

void *USBLibInterfaceCreate(void)
{
	USBLibInterface *i = calloc(1, sizeof(*i));
	if (!i)
		return NULL;
	i->plugIn = &plugin_vtable;
	i->interface = &interface_vtable;
	i->references = 1;
	return &i->plugIn;
}
