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
 * The part of IOUSBLib that talks to a host device. A device's interface
 * object and its interfaces' objects share one connection (one usbfs file,
 * since claims and transfers belong to the file they were made on), opened
 * on first use. Asynchronous transfers are reaped by a thread of the
 * connection and their callbacks are run from the run loop source the
 * caller created (CreateDeviceAsyncEventSource and the like), as IOUSBLib
 * documents.
 */
#ifndef IOUSBLIB_CONNECTION_H
#define IOUSBLIB_CONNECTION_H

#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <stdbool.h>
#include <stdint.h>
#include "HostUSB.h"

typedef struct USBLibConnection USBLibConnection;
typedef struct USBLibEventSource USBLibEventSource;

/* --- event sources ------------------------------------------------------ */

USBLibEventSource *USBLibEventSourceCreate(void);
void USBLibEventSourceRelease(USBLibEventSource *events);
/* Releases it for the object it was made for, whose callbacks must not run any
 * more (one that is running on another thread is not waited for) */
void USBLibEventSourceClose(USBLibEventSource *events);
CFRunLoopSourceRef USBLibEventSourceGetRunLoopSource(USBLibEventSource *events);

/* --- connections -------------------------------------------------------- */

/* The connection of the device at that usbfs address; one reference. */
USBLibConnection *USBLibConnectionGet(int busnum, int devnum);
void USBLibConnectionRelease(USBLibConnection *connection);

/* Opens the device node if it is not open yet. */
IOReturn USBLibConnectionOpen(USBLibConnection *connection);
int USBLibConnectionFD(USBLibConnection *connection);

/* An errno value (positive) from a transfer as an IOReturn */
IOReturn USBLibErrnoToIOReturn(int error);

/*
 * Claims an interface for owner (an interface object). Within one process
 * all claims are made on the same usbfs file, so the kernel would accept a
 * second claim; this keeps a second owner out as IOUSBLib does
 * (kIOReturnExclusiveAccess).
 */
IOReturn USBLibClaim(USBLibConnection *connection, uint8_t interface, const void *owner);
void USBLibUnclaim(USBLibConnection *connection, uint8_t interface, const void *owner);

/* Selects an alternate setting of a claimed interface */
IOReturn USBLibSetAlternate(USBLibConnection *connection, uint8_t interface, uint8_t alternate);

/* Resets the device. The claims stay their owners', with their alternate
 * settings; an error means that the reset or one of those failed. */
IOReturn USBLibReset(USBLibConnection *connection);

/*
 * Ends the use of the connection, for a device that is re-enumerating: what is
 * pending is aborted, the claims are given up, and whoever still has it gets
 * kIOReturnNoDevice. A lookup of the same address makes a new connection.
 */
void USBLibConnectionRetire(USBLibConnection *connection);
/* Whether it was retired, or a transfer found the device gone */
bool USBLibConnectionGone(USBLibConnection *connection);

/*
 * Synchronous requests. timeout is in milliseconds, 0 for none. On failure
 * *done is left alone. owner is the object that made the request, for
 * USBLibAbort. interface is the interface a control request is for, itself or
 * through one of its endpoints, or -1; USBLibRequestInterface finds it.
 */
int USBLibRequestInterface(const HostUSBDevice *host, int configuration, const IOUSBDevRequest *request);
IOReturn USBLibControl(USBLibConnection *connection, const IOUSBDevRequest *request, int interface, uint32_t timeout,
		const void *owner, uint32_t *done);
IOReturn USBLibTransfer(USBLibConnection *connection, uint8_t endpoint, bool interrupt, void *buffer,
		uint32_t length, uint32_t timeout, const void *owner, uint32_t *done);

/*
 * Asynchronous requests: callback(refcon, result, (void *) bytes) runs from
 * the event source's run loop once the transfer completed, failed, timed out
 * (kIOUSBTransactionTimeout) or was aborted (the reason given to USBLibAbort).
 * owner and interface are as for the synchronous ones.
 */
IOReturn USBLibControlAsync(USBLibConnection *connection, const IOUSBDevRequest *request, int interface,
		uint32_t timeout, const void *owner, USBLibEventSource *events, IOAsyncCallback1 callback, void *refcon);
IOReturn USBLibTransferAsync(USBLibConnection *connection, uint8_t endpoint, bool interrupt, void *buffer,
		uint32_t length, uint32_t timeout, const void *owner, USBLibEventSource *events, IOAsyncCallback1 callback,
		void *refcon);

/*
 * Ends the pending transfers on an endpoint (address with its direction
 * bit; 0 for the control requests) made by owner (NULL: by anyone). They
 * complete with reason, such as kIOReturnAborted or kIOUSBTransactionReturned.
 */
void USBLibAbort(USBLibConnection *connection, const void *owner, uint8_t endpoint, IOReturn reason);

/* Aborts everything owner started and waits until none of it is pending, so
 * that nothing is written to its buffers any more. */
void USBLibAbortOwner(USBLibConnection *connection, const void *owner);

/* Whether a transfer on an endpoint ended with a stall since the stall was
 * last cleared */
bool USBLibStalled(USBLibConnection *connection, uint8_t endpoint);
void USBLibClearStalled(USBLibConnection *connection, uint8_t endpoint);

#endif
