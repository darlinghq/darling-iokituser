// created for Darling

#include <IOKit/hid/IOHIDEventSystemClient.h>
#include <IOKit/hid/IOHIDEventSystemClientPrivate.h>
#include <CoreFoundation/CFRuntime.h>
#include <pthread.h>
#include "stub-log.h"

DARLING_STUB_HEADER;

// following the same pattern as `IOHIDValue.c`
typedef struct __IOHIDEventSystemClient {
	CFRuntimeBase cfBase;
} __IOHIDEventSystemClient;

static const CFRuntimeClass __IOHIDEventSystemClientClass = {
	0,                        // version
	"IOHIDEventSystemClient", // className
	NULL,                     // init
	NULL,                     // copy
	NULL,                     // finalize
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
	/* initialize runtime */
	if (__eventSystemClientTypeID == _kCFRuntimeNotATypeID)
		pthread_once(&__eventSystemClientTypeInit, __IOHIDEventSystemClientRegister);

	return __eventSystemClientTypeID;
};

CFTypeRef IOHIDEventSystemClientCopyProperty(IOHIDEventSystemClientRef client, CFStringRef key) {
	DARLING_STUB_LOG;
	return NULL;
};

IOHIDServiceClientRef IOHIDEventSystemClientCopyServiceForRegistryID(IOHIDEventSystemClientRef client, uint64_t id) {
	DARLING_STUB_LOG;
	return NULL;
};

CFArrayRef IOHIDEventSystemClientCopyServices(IOHIDEventSystemClientRef client) {
	DARLING_STUB_LOG;
	return CFArrayCreate(NULL, NULL, 0, NULL);
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreateWithType(CFAllocatorRef allocator, IOHIDEventSystemClientType client_type, CFDictionaryRef attrs) {
	DARLING_STUB_LOG;
	uint32_t size = sizeof(__IOHIDEventSystemClient) - sizeof(CFRuntimeBase);
	return (IOHIDEventSystemClientRef)_CFRuntimeCreateInstance(allocator, IOHIDEventSystemClientGetTypeID(), size, NULL);
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreate(CFAllocatorRef allocator) {
	return IOHIDEventSystemClientCreateWithType(allocator, 0, NULL);
};

// hidsystem.subproj/IOHIDEventSystemClient.h: a client that reads and sets the event system's properties. There is no event
// system here, so it is an empty client like IOHIDEventSystemClientCreate's: IOHIDEventSystemClientCopyProperty returns NULL and
// IOHIDEventSystemClientSetProperty false for it. World of Warcraft makes one at startup.
IOHIDEventSystemClientRef IOHIDEventSystemClientCreateSimpleClient(CFAllocatorRef allocator) {
	return IOHIDEventSystemClientCreateWithType(allocator, 0, NULL);
};

void IOHIDEventSystemClientSetMatching(IOHIDEventSystemClientRef client, CFDictionaryRef matching) {
};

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
