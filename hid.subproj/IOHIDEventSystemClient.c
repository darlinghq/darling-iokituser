// created for Darling

#include <IOKit/hid/IOHIDEventSystemClient.h>
#include <IOKit/hid/IOHIDEventSystemClientPrivate.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDServiceClientPrivate.h>
#include <CoreFoundation/CFRuntime.h>
#include <os/lock.h>
#include <pthread.h>
#include "stub-log.h"

DARLING_STUB_HEADER;

// following the same pattern as `IOHIDValue.c`
typedef struct __IOHIDEventSystemClient {
	CFRuntimeBase cfBase;
	os_unfair_lock lock;
	IOHIDManagerRef manager;
} __IOHIDEventSystemClient;

static void __IOHIDEventSystemClientFinalize(CFTypeRef object) {
	IOHIDEventSystemClientRef client = (IOHIDEventSystemClientRef)object;
	if (client->manager)
		CFRelease(client->manager);
}

static const CFRuntimeClass __IOHIDEventSystemClientClass = {
	0,                        // version
	"IOHIDEventSystemClient", // className
	NULL,                     // init
	NULL,                     // copy
	__IOHIDEventSystemClientFinalize,
	NULL,                     // equal
	NULL,                     // hash
	NULL,                     // copyFormattingDesc
	NULL,                     // copyDebugDesc
	NULL,                     // reclaim
	NULL,                     // refcount
};

static CFTypeID __eventSystemClientTypeID = _kCFRuntimeNotATypeID;
static pthread_once_t __eventSystemClientTypeInit = PTHREAD_ONCE_INIT;

void __IOHIDEventSystemClientRegister() {
	__eventSystemClientTypeID = _CFRuntimeRegisterClass(&__IOHIDEventSystemClientClass);
};

CFTypeID IOHIDEventSystemClientGetTypeID(void) {
	pthread_once(&__eventSystemClientTypeInit, __IOHIDEventSystemClientRegister);
	return __eventSystemClientTypeID;
};

CFTypeRef IOHIDEventSystemClientCopyProperty(IOHIDEventSystemClientRef client, CFStringRef key) {
	DARLING_STUB_LOG;
	return NULL;
};

IOHIDServiceClientRef IOHIDEventSystemClientCopyServiceForRegistryID(IOHIDEventSystemClientRef client, uint64_t id) {
	CFArrayRef services = IOHIDEventSystemClientCopyServices(client);
	if (!services)
		return NULL;

	IOHIDServiceClientRef result = NULL;
	for (CFIndex index = 0, count = CFArrayGetCount(services); index < count; index++) {
		IOHIDServiceClientRef service = (IOHIDServiceClientRef)CFArrayGetValueAtIndex(services, index);
		CFTypeRef serviceID = IOHIDServiceClientGetRegistryID(service);
		int64_t value;
		if (serviceID && CFNumberGetValue((CFNumberRef)serviceID, kCFNumberSInt64Type, &value) && (uint64_t)value == id) {
			result = (IOHIDServiceClientRef)CFRetain(service);
			break;
		}
	}
	CFRelease(services);
	return result;
};

static void __IOHIDEventSystemClientAppendService(const void *value, void *context) {
	IOHIDServiceClientRef service = _IOHIDServiceClientCreateWithDevice((IOHIDDeviceRef)value);
	if (service) {
		CFArrayAppendValue((CFMutableArrayRef)context, service);
		CFRelease(service);
	}
}

CFArrayRef IOHIDEventSystemClientCopyServices(IOHIDEventSystemClientRef client) {
	CFAllocatorRef allocator = CFGetAllocator(client);
	CFMutableArrayRef services = CFArrayCreateMutable(allocator, 0, &kCFTypeArrayCallBacks);
	if (!services)
		return NULL;

	os_unfair_lock_lock(&client->lock);
	if (!client->manager) {
		client->manager = IOHIDManagerCreate(allocator, kIOHIDManagerOptionNone);
		if (client->manager)
			IOHIDManagerSetDeviceMatchingMultiple(client->manager, NULL);
	}
	CFSetRef devices = IOHIDManagerCopyDevices(client->manager);
	os_unfair_lock_unlock(&client->lock);

	if (devices) {
		CFSetApplyFunction(devices, __IOHIDEventSystemClientAppendService, services);
		CFRelease(devices);
	}
	return services;
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreateWithType(CFAllocatorRef allocator, IOHIDEventSystemClientType client_type, CFDictionaryRef attrs) {
	uint32_t size = sizeof(__IOHIDEventSystemClient) - sizeof(CFRuntimeBase);
	IOHIDEventSystemClientRef client = (IOHIDEventSystemClientRef)_CFRuntimeCreateInstance(allocator, IOHIDEventSystemClientGetTypeID(), size, NULL);
	if (client)
		client->lock = OS_UNFAIR_LOCK_INIT;
	return client;
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreate(CFAllocatorRef allocator) {
	return IOHIDEventSystemClientCreateWithType(allocator, 0, NULL);
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreateSimpleClient(CFAllocatorRef allocator) {
	return IOHIDEventSystemClientCreateWithType(allocator, 0, NULL);
};

void IOHIDEventSystemClientSetMatching(IOHIDEventSystemClientRef client, CFDictionaryRef matching) {
	CFArrayRef multiple = NULL;
	if (matching) {
		const void *value = matching;
		multiple = CFArrayCreate(CFGetAllocator(client), &value, 1, &kCFTypeArrayCallBacks);
		if (!multiple)
			return;
	}
	IOHIDEventSystemClientSetMatchingMultiple(client, multiple);
	if (multiple)
		CFRelease(multiple);
};

void IOHIDEventSystemClientSetMatchingMultiple(IOHIDEventSystemClientRef client, CFArrayRef multiple) {
	os_unfair_lock_lock(&client->lock);
	if (!client->manager)
		client->manager = IOHIDManagerCreate(CFGetAllocator(client), kIOHIDManagerOptionNone);
	if (client->manager)
		IOHIDManagerSetDeviceMatchingMultiple(client->manager, multiple);
	os_unfair_lock_unlock(&client->lock);
}

Boolean IOHIDEventSystemClientSetProperty(IOHIDEventSystemClientRef client, CFStringRef key, CFTypeRef property) {
	DARLING_STUB_LOG;
	return 0;
};

// There is no event system to deliver events or service changes, so the client never calls back;
// the queue is not used.
void IOHIDEventSystemClientSetDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue) {
};

void IOHIDEventSystemClientActivate(IOHIDEventSystemClientRef client) {
};

void IOHIDEventSystemClientCancel(IOHIDEventSystemClientRef client) {
};
