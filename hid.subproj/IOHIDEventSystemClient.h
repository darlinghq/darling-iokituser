// created for Darling
//
// same deal as with `IOHIDEvent.h`

#ifndef _IOKIT_IOHIDEVENTSYSTEMCLIENT_H
#define _IOKIT_IOHIDEVENTSYSTEMCLIENT_H

#include <IOKit/hidsystem/IOHIDEventSystemClient.h>
#include <IOKit/hidsystem/IOHIDServiceClient.h>
#include <IOKit/hid/IOHIDServiceClient.h>
#include <IOKit/hid/IOHIDEvent.h>
#include <dispatch/dispatch.h>

// i'm actually not sure what kind of type this is
typedef uint32_t IOHIDEventSystemClientType;

enum {
	kIOHIDEventSystemClientTypeAdmin,
	kIOHIDEventSystemClientTypeMonitor,
	kIOHIDEventSystemClientTypePassive,
	kIOHIDEventSystemClientTypeRateControlled,
	kIOHIDEventSystemClientTypeSimple,
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreateWithType(CFAllocatorRef allocator, IOHIDEventSystemClientType client_type, CFDictionaryRef attrs);

IOHIDEventSystemClientRef IOHIDEventSystemClientCreate(CFAllocatorRef allocator);

void IOHIDEventSystemClientSetMatching(IOHIDEventSystemClientRef client, CFDictionaryRef matching);
void IOHIDEventSystemClientSetMatchingMultiple(IOHIDEventSystemClientRef client, CFArrayRef multiple);

IOHIDServiceClientRef IOHIDEventSystemClientCopyServiceForRegistryID(IOHIDEventSystemClientRef client, uint64_t id);

void IOHIDEventSystemClientRegisterDeviceMatchingCallback(IOHIDEventSystemClientRef client,
	IOHIDServiceClientCallback callback, void *target, void *refcon);
void IOHIDEventSystemClientRegisterEventCallback(IOHIDEventSystemClientRef client,
	IOHIDEventCallback callback, void *target, void *refcon);
void IOHIDEventSystemClientUnregisterEventCallback(IOHIDEventSystemClientRef client,
	IOHIDEventCallback callback, void *target, void *refcon);

#if __BLOCKS__
typedef void (^IOHIDEventBlock)(void *target, void *refcon, void *sender, IOHIDEventRef event);
void IOHIDEventSystemClientRegisterEventBlock(IOHIDEventSystemClientRef client,
	IOHIDEventBlock block, void *target, void *refcon);
#endif

typedef boolean_t (*IOHIDEventFilterCallback)(void *target, void *refcon, void *sender, IOHIDEventRef event);
void IOHIDEventSystemClientRegisterEventFilterCallback(IOHIDEventSystemClientRef client,
	IOHIDEventFilterCallback callback, void *target, void *refcon);
void IOHIDEventSystemClientRegisterEventFilterCallbackWithPriority(IOHIDEventSystemClientRef client,
	int32_t priority, IOHIDEventFilterCallback callback, void *target, void *refcon);
void IOHIDEventSystemClientUnregisterEventFilterCallback(IOHIDEventSystemClientRef client,
	IOHIDEventFilterCallback callback, void *target, void *refcon);

// The queue the client's callbacks run on, set before the client is activated.
void IOHIDEventSystemClientSetDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue);
// Schedule sets the queue and activates the client in one operation.
void IOHIDEventSystemClientScheduleWithDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue);
void IOHIDEventSystemClientUnscheduleFromDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue);

// Deliver callbacks on the specified run loop. A client can use multiple modes on that loop.
void IOHIDEventSystemClientScheduleWithRunLoop(IOHIDEventSystemClientRef client, CFRunLoopRef runLoop, CFStringRef mode);
void IOHIDEventSystemClientUnscheduleWithRunLoop(IOHIDEventSystemClientRef client, CFRunLoopRef runLoop, CFStringRef mode);

void IOHIDEventSystemClientActivate(IOHIDEventSystemClientRef client);
void IOHIDEventSystemClientCancel(IOHIDEventSystemClientRef client);

#endif // _IOKIT_IOHIDEVENTSYSTEMCLIENT_H
