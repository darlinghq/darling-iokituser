// created for Darling

#include <IOKit/hid/IOHIDEventSystemClient.h>
#include <IOKit/hid/IOHIDEventSystemClientPrivate.h>
#include <IOKit/hid/IOHIDEventPrivate.h>
#include <IOKit/hid/IOHIDDevicePrivate.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDServiceClientPrivate.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <CoreFoundation/CFRuntime.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include "stub-log.h"

DARLING_STUB_HEADER;

typedef struct {
	IOHIDServiceClientCallback callback;
	void *target;
	void *refcon;
} __IOHIDServiceCallback;

typedef struct {
	IOHIDEventCallback callback;
	IOHIDEventFilterCallback filter;
	void *target;
	void *refcon;
	int32_t priority;
	IOHIDEventBlock block; // kept by the blocks of the client state
} __IOHIDEventCallback;

typedef struct {
	os_unfair_lock lock;
	atomic_uint refCount;
	CFArrayRef entries;
	CFMutableDictionaryRef services;
	CFMutableArrayRef blocks;
} __IOHIDEventSystemClientState;

typedef struct {
	__IOHIDServiceCallback match;
	__IOHIDEventSystemClientState *state;
	dispatch_queue_t queue;
	CFRunLoopRef runLoop;
	CFMutableSetRef modes;
	CFRunLoopSourceRef source;
	os_unfair_lock pendingLock;
	CFMutableArrayRef pending;
	atomic_uint refCount;
	atomic_bool cancelled;
} __IOHIDServiceDelivery;

typedef struct __IOHIDEventSystemClient {
	CFRuntimeBase cfBase;
	os_unfair_lock lock;
	IOHIDManagerRef manager;
	CFArrayRef matching;
	dispatch_queue_t queue;
	__IOHIDServiceCallback match;
	__IOHIDEventSystemClientState *state;
	__IOHIDServiceDelivery *delivery;
	IOHIDEventSystemClientType type;
	bool cancelled;
} __IOHIDEventSystemClient;

static void __IOHIDEventSystemClientStateRelease(__IOHIDEventSystemClientState *state) {
	if (state && atomic_fetch_sub(&state->refCount, 1) == 1) {
		if (state->entries)
			CFRelease(state->entries);
		if (state->services)
			CFRelease(state->services);
		if (state->blocks)
			CFRelease(state->blocks);
		free(state);
	}
}

static void __IOHIDServiceDeliveryRelease(__IOHIDServiceDelivery *delivery) {
	if (atomic_fetch_sub(&delivery->refCount, 1) == 1) {
		__IOHIDEventSystemClientStateRelease(delivery->state);
		if (delivery->runLoop)
			CFRelease(delivery->runLoop);
		if (delivery->modes)
			CFRelease(delivery->modes);
		dispatch_release(delivery->queue);
		free(delivery);
	}
}

static void __IOHIDServiceDeliveryStop(IOHIDManagerRef manager, __IOHIDServiceDelivery *delivery) {
	atomic_store(&delivery->cancelled, true);
	os_unfair_lock_lock(&delivery->pendingLock);
	CFRunLoopSourceRef source = delivery->source;
	delivery->source = NULL;
	CFArrayRef pending = delivery->pending;
	delivery->pending = NULL;
	os_unfair_lock_unlock(&delivery->pendingLock);
	if (source) {
		CFRunLoopSourceInvalidate(source);
		CFRelease(source);
	}
	if (pending)
		CFRelease(pending);
	IOHIDManagerCancel(manager);
}

static void __IOHIDEventSystemClientFinalize(CFTypeRef object) {
	IOHIDEventSystemClientRef client = (IOHIDEventSystemClientRef)object;
	if (client->delivery)
		__IOHIDServiceDeliveryStop(client->manager, client->delivery);
	if (client->matching)
		CFRelease(client->matching);
	if (client->manager)
		CFRelease(client->manager);
	if (client->queue)
		dispatch_release(client->queue);
	__IOHIDEventSystemClientStateRelease(client->state);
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

static IOHIDServiceClientRef __IOHIDEventSystemClientCopyService(__IOHIDEventSystemClientState *state,
		IOHIDDeviceRef device, bool removing) {
	uint64_t registryID = IOHIDDeviceGetRegistryEntryID(device);
	CFNumberRef key = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &registryID);
	if (!key)
		return NULL;

	os_unfair_lock_lock(&state->lock);
	IOHIDServiceClientRef service = (IOHIDServiceClientRef)CFDictionaryGetValue(state->services, key);
	if (service) {
		CFRetain(service);
		if (removing)
			CFDictionaryRemoveValue(state->services, key);
	} else if (!removing) {
		service = _IOHIDServiceClientCreateWithDevice(device);
		if (service)
			CFDictionarySetValue(state->services, key, service);
	}
	os_unfair_lock_unlock(&state->lock);
	CFRelease(key);
	return service;
}

struct __IOHIDServiceEnumeration {
	__IOHIDEventSystemClientState *state;
	CFMutableArrayRef services;
};

static void __IOHIDEventSystemClientAppendService(const void *value, void *context) {
	struct __IOHIDServiceEnumeration *enumeration = context;
	IOHIDServiceClientRef service = __IOHIDEventSystemClientCopyService(enumeration->state, (IOHIDDeviceRef)value, false);
	if (service) {
		CFArrayAppendValue(enumeration->services, service);
		CFRelease(service);
	}
}

static IOHIDManagerRef __IOHIDEventSystemClientCreateManager(CFAllocatorRef allocator, CFArrayRef multiple) {
	IOHIDManagerRef manager = IOHIDManagerCreate(allocator, kIOHIDManagerOptionNone);
	if (manager)
		IOHIDManagerSetDeviceMatchingMultiple(manager, multiple);
	return manager;
}

static void __IOHIDEventSystemClientDeliverEvent(CFArrayRef entries, IOHIDServiceClientRef service, IOHIDEventRef event);

static void __IOHIDEventSystemClientDeliverService(__IOHIDServiceDelivery *delivery, IOHIDServiceClientRef service,
		bool removed) {
	if (removed)
		_IOHIDServiceClientNotifyRemoval(service);
	else
		delivery->match.callback(delivery->match.target, delivery->match.refcon, service);
}

static const void *__IOHIDServiceDeliverySourceRetain(const void *info) {
	__IOHIDServiceDelivery *delivery = (__IOHIDServiceDelivery *)info;
	atomic_fetch_add(&delivery->refCount, 1);
	return info;
}

static void __IOHIDServiceDeliverySourceRelease(const void *info) {
	__IOHIDServiceDeliveryRelease((__IOHIDServiceDelivery *)info);
}

static void __IOHIDServiceDeliveryRunLoopPerform(void *info) {
	__IOHIDServiceDelivery *delivery = info;
	os_unfair_lock_lock(&delivery->pendingLock);
	CFArrayRef pending = delivery->pending;
	delivery->pending = NULL;
	os_unfair_lock_unlock(&delivery->pendingLock);
	if (!pending)
		return;

	CFIndex count = CFArrayGetCount(pending);
	for (CFIndex index = 0; index < count && !atomic_load(&delivery->cancelled); index++) {
		CFArrayRef item = CFArrayGetValueAtIndex(pending, index);
		IOHIDServiceClientRef service = (IOHIDServiceClientRef)CFArrayGetValueAtIndex(item, 0);
		if (CFArrayGetCount(item) == 2) {
			bool removed = CFArrayGetValueAtIndex(item, 1) == kCFBooleanTrue;
			__IOHIDEventSystemClientDeliverService(delivery, service, removed);
		} else {
			IOHIDEventRef event = (IOHIDEventRef)CFArrayGetValueAtIndex(item, 1);
			CFArrayRef entries = CFArrayGetValueAtIndex(item, 2);
			__IOHIDEventSystemClientDeliverEvent(entries, service, event);
		}
	}
	CFRelease(pending);
}

static void __IOHIDServiceDeliveryEnqueue(__IOHIDServiceDelivery *delivery, const void **values, CFIndex count) {
	CFArrayRef item = CFArrayCreate(kCFAllocatorDefault, values, count, &kCFTypeArrayCallBacks);
	if (!item)
		return;

	// The source retains this delivery until the run loop finishes its
	// callback. Stop detaches the source and discards any pending items.
	CFRunLoopSourceRef source = NULL;
	os_unfair_lock_lock(&delivery->pendingLock);
	if (delivery->source && !atomic_load(&delivery->cancelled)) {
		if (!delivery->pending)
			delivery->pending = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
		if (delivery->pending) {
			CFArrayAppendValue(delivery->pending, item);
			source = CFRetain(delivery->source);
		}
	}
	os_unfair_lock_unlock(&delivery->pendingLock);
	if (source) {
		CFRunLoopSourceSignal(source);
		CFRunLoopWakeUp(delivery->runLoop);
		CFRelease(source);
	}
	CFRelease(item);
}

static void __IOHIDEventSystemClientQueueService(__IOHIDServiceDelivery *delivery, IOHIDDeviceRef device, bool removed) {
	// Defer notifications until the manager has finished updating its device
	// list. A client can enumerate services from either callback.
	atomic_fetch_add(&delivery->refCount, 1);
	CFRetain(device);
	dispatch_async(delivery->queue, ^{
		if (!atomic_load(&delivery->cancelled)) {
			IOHIDServiceClientRef service = __IOHIDEventSystemClientCopyService(delivery->state, device, removed);
			if (service) {
				if (delivery->runLoop) {
					const void *values[] = {service, removed ? kCFBooleanTrue : kCFBooleanFalse};
					__IOHIDServiceDeliveryEnqueue(delivery, values, 2);
				} else {
					__IOHIDEventSystemClientDeliverService(delivery, service, removed);
				}
				CFRelease(service);
			}
		}
		CFRelease(device);
		__IOHIDServiceDeliveryRelease(delivery);
	});
}

static void __IOHIDEventSystemClientDeviceMatched(void *context, IOReturn result, void *sender, IOHIDDeviceRef device) {
	__IOHIDServiceDelivery *delivery = context;
	if (result == kIOReturnSuccess && !atomic_load(&delivery->cancelled))
		__IOHIDEventSystemClientQueueService(delivery, device, false);
}

static void __IOHIDEventSystemClientDeviceRemoved(void *context, IOReturn result, void *sender, IOHIDDeviceRef device) {
	__IOHIDServiceDelivery *delivery = context;
	if (result == kIOReturnSuccess && !atomic_load(&delivery->cancelled))
		__IOHIDEventSystemClientQueueService(delivery, device, true);
}

static void __IOHIDEventSystemClientDeliverEvent(CFArrayRef entries, IOHIDServiceClientRef service, IOHIDEventRef event) {
	CFIndex count = CFArrayGetCount(entries);
	for (CFIndex index = 0; index < count; index++) {
		CFDataRef data = CFArrayGetValueAtIndex(entries, index);
		__IOHIDEventCallback entry;
		CFDataGetBytes(data, CFRangeMake(0, sizeof(entry)), (UInt8 *)&entry);
		if (entry.filter && entry.filter(entry.target, entry.refcon, service, event))
			return;
	}
	for (CFIndex index = 0; index < count; index++) {
		CFDataRef data = CFArrayGetValueAtIndex(entries, index);
		__IOHIDEventCallback entry;
		CFDataGetBytes(data, CFRangeMake(0, sizeof(entry)), (UInt8 *)&entry);
		if (entry.callback)
			entry.callback(entry.target, entry.refcon, service, event);
		if (entry.block)
			entry.block(entry.target, entry.refcon, service, event);
	}
}

static void __IOHIDEventSystemClientInputValue(void *context, IOReturn result, void *sender, IOHIDValueRef value) {
	__IOHIDServiceDelivery *delivery = context;
	if (result != kIOReturnSuccess || !sender || !value || atomic_load(&delivery->cancelled))
		return;

	IOHIDElementRef element = IOHIDValueGetElement(value);
	if (!element || !IOHIDElementIsRelative(element))
		return;

	uint32_t page = IOHIDElementGetUsagePage(element);
	uint32_t usage = IOHIDElementGetUsage(element);
	bool vertical = page == kHIDPage_GenericDesktop && usage == kHIDUsage_GD_Wheel;
	bool horizontal = page == kHIDPage_Consumer && usage == kHIDUsage_Csmr_ACPan;
	if (!vertical && !horizontal)
		return;

	IOHIDFloat delta = IOHIDValueGetIntegerValue(value);
	if (delta == 0)
		return;

	__IOHIDEventSystemClientState *state = delivery->state;
	os_unfair_lock_lock(&state->lock);
	CFArrayRef entries = state->entries;
	if (entries)
		CFRetain(entries);
	os_unfair_lock_unlock(&state->lock);
	if (!entries)
		return;

	IOHIDDeviceRef device = (IOHIDDeviceRef)sender;
	IOHIDServiceClientRef service = __IOHIDEventSystemClientCopyService(delivery->state, device, false);
	if (!service) {
		CFRelease(entries);
		return;
	}

	IOHIDEventRef event = IOHIDEventCreateScrollEvent(kCFAllocatorDefault,
		IOHIDValueGetTimeStamp(value), horizontal ? delta : 0, vertical ? delta : 0, 0, 0);
	if (event) {
		_IOHIDEventSetSenderID(event, IOHIDDeviceGetRegistryEntryID(device));
		if (delivery->runLoop) {
			const void *values[] = {service, event, entries};
			__IOHIDServiceDeliveryEnqueue(delivery, values, 3);
		} else {
			__IOHIDEventSystemClientDeliverEvent(entries, service, event);
		}
		CFRelease(event);
	}
	CFRelease(service);
	CFRelease(entries);
}

static void __IOHIDServiceDeliveryAddMode(const void *value, void *info) {
	__IOHIDServiceDelivery *delivery = info;
	CFRunLoopAddSource(delivery->runLoop, delivery->source, (CFStringRef)value);
}

// The manager holds the delivery context until its queue has drained. This lets
// a callback cancel or release the event client without retaining it indefinitely.
static __IOHIDServiceDelivery *__IOHIDEventSystemClientStartManager(IOHIDEventSystemClientRef client,
		IOHIDManagerRef manager, CFRunLoopRef runLoop, CFSetRef modes) {
	__IOHIDServiceDelivery *delivery = calloc(1, sizeof(*delivery));
	if (!delivery)
		return NULL;

	delivery->match = client->match;
	delivery->queue = dispatch_queue_create_with_target("IOHIDEventSystemClient", DISPATCH_QUEUE_SERIAL, client->queue);
	if (!delivery->queue) {
		free(delivery);
		return NULL;
	}
	atomic_init(&delivery->refCount, 1);
	atomic_init(&delivery->cancelled, false);
	delivery->state = client->state;
	atomic_fetch_add(&delivery->state->refCount, 1);
	delivery->pendingLock = OS_UNFAIR_LOCK_INIT;
	if (runLoop) {
		delivery->runLoop = CFRetain(runLoop);
		delivery->modes = CFSetCreateMutableCopy(kCFAllocatorDefault, 0, modes);
		if (!delivery->modes) {
			__IOHIDServiceDeliveryRelease(delivery);
			return NULL;
		}
		CFRunLoopSourceContext context = {
			.info = delivery,
			.retain = __IOHIDServiceDeliverySourceRetain,
			.release = __IOHIDServiceDeliverySourceRelease,
			.perform = __IOHIDServiceDeliveryRunLoopPerform,
		};
		delivery->source = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &context);
		if (!delivery->source) {
			__IOHIDServiceDeliveryRelease(delivery);
			return NULL;
		}
		CFSetApplyFunction(delivery->modes, __IOHIDServiceDeliveryAddMode, delivery);
	}
	if (delivery->match.callback)
		IOHIDManagerRegisterDeviceMatchingCallback(manager, __IOHIDEventSystemClientDeviceMatched, delivery);
	IOHIDManagerRegisterDeviceRemovalCallback(manager, __IOHIDEventSystemClientDeviceRemoved, delivery);
	bool deliversEvents = client->type != kIOHIDEventSystemClientTypeSimple;
	if (deliversEvents) {
		IOHIDManagerRegisterInputValueCallback(manager, __IOHIDEventSystemClientInputValue, delivery);
		IOHIDManagerOpen(manager, kIOHIDOptionsTypeNone);
	}

	IOHIDManagerSetDispatchQueue(manager, delivery->queue);
	CFRetain(manager);
	IOHIDManagerSetCancelHandler(manager, ^{
		if (deliversEvents)
			IOHIDManagerClose(manager, kIOHIDOptionsTypeNone);
		__IOHIDServiceDeliveryRelease(delivery);
		CFRelease(manager);
	});
	IOHIDManagerActivate(manager);
	return delivery;
}

CFArrayRef IOHIDEventSystemClientCopyServices(IOHIDEventSystemClientRef client) {
	CFAllocatorRef allocator = CFGetAllocator(client);
	CFMutableArrayRef services = CFArrayCreateMutable(allocator, 0, &kCFTypeArrayCallBacks);
	if (!services)
		return NULL;

	os_unfair_lock_lock(&client->lock);
	if (!client->manager && !client->cancelled)
		client->manager = __IOHIDEventSystemClientCreateManager(allocator, client->matching);
	CFSetRef devices = IOHIDManagerCopyDevices(client->manager);
	os_unfair_lock_unlock(&client->lock);

	if (devices) {
		struct __IOHIDServiceEnumeration enumeration = {client->state, services};
		CFSetApplyFunction(devices, __IOHIDEventSystemClientAppendService, &enumeration);
		CFRelease(devices);
	}
	return services;
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreateWithType(CFAllocatorRef allocator, IOHIDEventSystemClientType client_type, CFDictionaryRef attrs) {
	uint32_t size = sizeof(__IOHIDEventSystemClient) - sizeof(CFRuntimeBase);
	IOHIDEventSystemClientRef client = (IOHIDEventSystemClientRef)_CFRuntimeCreateInstance(allocator, IOHIDEventSystemClientGetTypeID(), size, NULL);
	if (!client)
		return NULL;
	client->lock = OS_UNFAIR_LOCK_INIT;
	client->type = client_type;
	client->state = calloc(1, sizeof(*client->state));
	if (!client->state) {
		CFRelease(client);
		return NULL;
	}
	client->state->lock = OS_UNFAIR_LOCK_INIT;
	atomic_init(&client->state->refCount, 1);
	client->state->services = CFDictionaryCreateMutable(CFGetAllocator(client), 0,
		&kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	if (!client->state->services) {
		CFRelease(client);
		return NULL;
	}
	return client;
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreate(CFAllocatorRef allocator) {
	return IOHIDEventSystemClientCreateWithType(allocator, 0, NULL);
};

IOHIDEventSystemClientRef IOHIDEventSystemClientCreateSimpleClient(CFAllocatorRef allocator) {
	return IOHIDEventSystemClientCreateWithType(allocator, kIOHIDEventSystemClientTypeSimple, NULL);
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
	if (client->cancelled) {
		os_unfair_lock_unlock(&client->lock);
		return;
	}
	CFArrayRef oldMatching = client->matching;
	client->matching = multiple ? CFRetain(multiple) : NULL;
	if (oldMatching)
		CFRelease(oldMatching);
	if (!client->manager) {
		client->manager = __IOHIDEventSystemClientCreateManager(CFGetAllocator(client), multiple);
	} else if (!client->delivery) {
		IOHIDManagerSetDeviceMatchingMultiple(client->manager, multiple);
	} else {
		// IOHIDManager's matching is fixed after activation. Start a manager
		// with the new match and let the previous one drain on cancellation.
		IOHIDManagerRef replacement = __IOHIDEventSystemClientCreateManager(CFGetAllocator(client), multiple);
		if (replacement) {
			__IOHIDServiceDelivery *previousDelivery = client->delivery;
			__IOHIDServiceDelivery *replacementDelivery = __IOHIDEventSystemClientStartManager(client, replacement,
				previousDelivery->runLoop, previousDelivery->modes);
			if (replacementDelivery) {
				IOHIDManagerRef previous = client->manager;
				atomic_store(&previousDelivery->cancelled, true);
				client->manager = replacement;
				client->delivery = replacementDelivery;
				os_unfair_lock_unlock(&client->lock);
				__IOHIDServiceDeliveryStop(previous, previousDelivery);
				CFRelease(previous);
				return;
			}
			CFRelease(replacement);
		}
	}
	os_unfair_lock_unlock(&client->lock);
}

Boolean IOHIDEventSystemClientSetProperty(IOHIDEventSystemClientRef client, CFStringRef key, CFTypeRef property) {
	DARLING_STUB_LOG;
	return 0;
};

void IOHIDEventSystemClientRegisterDeviceMatchingCallback(IOHIDEventSystemClientRef client, IOHIDServiceClientCallback callback, void *target, void *refcon) {
	os_unfair_lock_lock(&client->lock);
	if (!client->delivery && !client->cancelled)
		client->match = (__IOHIDServiceCallback){ .callback = callback, .target = target, .refcon = refcon };
	os_unfair_lock_unlock(&client->lock);
}

static void __IOHIDEventSystemClientUpdateCallback(IOHIDEventSystemClientRef client, __IOHIDEventCallback entry, bool remove) {
	if (!entry.callback && !entry.filter && !entry.block)
		return;

	__IOHIDEventSystemClientState *state = client->state;
	os_unfair_lock_lock(&state->lock);
	CFArrayRef previous = state->entries;
	CFIndex count = previous ? CFArrayGetCount(previous) : 0;
	CFIndex insertion = count;
	CFIndex index = 0;
	for (; index < count; index++) {
		CFDataRef data = CFArrayGetValueAtIndex(previous, index);
		__IOHIDEventCallback current;
		CFDataGetBytes(data, CFRangeMake(0, sizeof(current)), (UInt8 *)&current);
		if (current.callback == entry.callback && current.filter == entry.filter && current.block == entry.block &&
		    current.target == entry.target && current.refcon == entry.refcon)
			break;
		if (!remove && insertion == count && entry.filter && current.filter &&
		    entry.priority > current.priority)
			insertion = index;
	}
	if ((remove && index == count) || (!remove && index < count)) {
		os_unfair_lock_unlock(&state->lock);
		return;
	}

	if (entry.block && !state->blocks)
		state->blocks = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
	if (entry.block && !state->blocks) {
		os_unfair_lock_unlock(&state->lock);
		return;
	}

	CFMutableArrayRef next = previous
		? CFArrayCreateMutableCopy(kCFAllocatorDefault, 0, previous)
		: CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
	if (!next) {
		os_unfair_lock_unlock(&state->lock);
		return;
	}

	if (remove) {
		CFArrayRemoveValueAtIndex(next, index);
	} else {
		CFDataRef data = CFDataCreate(kCFAllocatorDefault, (const UInt8 *)&entry, sizeof(entry));
		if (!data) {
			CFRelease(next);
			os_unfair_lock_unlock(&state->lock);
			return;
		}
		CFArrayInsertValueAtIndex(next, insertion, data);
		if (entry.block)
			CFArrayAppendValue(state->blocks, entry.block);
		CFRelease(data);
	}
	if (CFArrayGetCount(next) == 0) {
		CFRelease(next);
		next = NULL;
	}
	state->entries = next;
	os_unfair_lock_unlock(&state->lock);
	if (previous)
		CFRelease(previous);
}

void IOHIDEventSystemClientRegisterEventCallback(IOHIDEventSystemClientRef client, IOHIDEventCallback callback, void *target, void *refcon) {
	__IOHIDEventSystemClientUpdateCallback(client, (__IOHIDEventCallback){
		.callback = callback, .target = target, .refcon = refcon,
	}, false);
}

void IOHIDEventSystemClientUnregisterEventCallback(IOHIDEventSystemClientRef client, IOHIDEventCallback callback, void *target, void *refcon) {
	__IOHIDEventSystemClientUpdateCallback(client, (__IOHIDEventCallback){
		.callback = callback, .target = target, .refcon = refcon,
	}, true);
}

// Private, imported by FaceTime. The block lives as long as the client.
void IOHIDEventSystemClientRegisterEventBlock(IOHIDEventSystemClientRef client, IOHIDEventBlock block, void *target, void *refcon) {
	if (!block)
		return;
	block = Block_copy(block);
	__IOHIDEventSystemClientUpdateCallback(client, (__IOHIDEventCallback){
		.block = block, .target = target, .refcon = refcon,
	}, false);
	Block_release(block);
}

void IOHIDEventSystemClientRegisterEventFilterCallback(IOHIDEventSystemClientRef client, IOHIDEventFilterCallback callback, void *target, void *refcon) {
	IOHIDEventSystemClientRegisterEventFilterCallbackWithPriority(client, 0, callback, target, refcon);
}

void IOHIDEventSystemClientRegisterEventFilterCallbackWithPriority(IOHIDEventSystemClientRef client, int32_t priority,
		IOHIDEventFilterCallback callback, void *target, void *refcon) {
	__IOHIDEventSystemClientUpdateCallback(client, (__IOHIDEventCallback){
		.filter = callback, .target = target, .refcon = refcon, .priority = priority,
	}, false);
}

void IOHIDEventSystemClientUnregisterEventFilterCallback(IOHIDEventSystemClientRef client, IOHIDEventFilterCallback callback, void *target, void *refcon) {
	__IOHIDEventSystemClientUpdateCallback(client, (__IOHIDEventCallback){
		.filter = callback, .target = target, .refcon = refcon,
	}, true);
}

void IOHIDEventSystemClientSetDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue) {
	os_unfair_lock_lock(&client->lock);
	if (queue && !client->queue && !client->delivery && !client->cancelled) {
		dispatch_retain(queue);
		client->queue = queue;
	}
	os_unfair_lock_unlock(&client->lock);
};

void IOHIDEventSystemClientActivate(IOHIDEventSystemClientRef client) {
	os_unfair_lock_lock(&client->lock);
	if (client->queue && !client->delivery && !client->cancelled) {
		if (!client->manager)
			client->manager = __IOHIDEventSystemClientCreateManager(CFGetAllocator(client), client->matching);
		if (client->manager)
			client->delivery = __IOHIDEventSystemClientStartManager(client, client->manager, NULL, NULL);
	}
	os_unfair_lock_unlock(&client->lock);
};

void IOHIDEventSystemClientCancel(IOHIDEventSystemClientRef client) {
	os_unfair_lock_lock(&client->lock);
	IOHIDManagerRef manager = client->manager;
	__IOHIDServiceDelivery *delivery = client->delivery;
	if (delivery)
		atomic_store(&delivery->cancelled, true);
	client->cancelled = true;
	client->delivery = NULL;
	os_unfair_lock_unlock(&client->lock);

	if (delivery)
		__IOHIDServiceDeliveryStop(manager, delivery);
};

void IOHIDEventSystemClientScheduleWithDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue) {
	IOHIDEventSystemClientSetDispatchQueue(client, queue);
	IOHIDEventSystemClientActivate(client);
}

// Private, imported by FaceTime. This ends the client: on macOS 26.7.3 scheduling it again crashes.
void IOHIDEventSystemClientUnscheduleFromDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue) {
	IOHIDEventSystemClientCancel(client);
}

void IOHIDEventSystemClientScheduleWithRunLoop(IOHIDEventSystemClientRef client, CFRunLoopRef runLoop, CFStringRef mode) {
	if (!runLoop || !mode)
		return;

	os_unfair_lock_lock(&client->lock);
	__IOHIDServiceDelivery *delivery = client->delivery;
	if (delivery && delivery->runLoop == runLoop && !CFSetContainsValue(delivery->modes, mode)) {
		CFSetAddValue(delivery->modes, mode);
		__IOHIDServiceDeliveryAddMode(mode, delivery);
	} else if (!client->queue && !delivery && !client->cancelled) {
		if (!client->manager)
			client->manager = __IOHIDEventSystemClientCreateManager(CFGetAllocator(client), client->matching);
		if (client->manager) {
			const void *value = mode;
			CFSetRef modes = CFSetCreate(kCFAllocatorDefault, &value, 1, &kCFTypeSetCallBacks);
			if (modes) {
				client->delivery = __IOHIDEventSystemClientStartManager(client, client->manager, runLoop, modes);
				CFRelease(modes);
			}
		}
	}
	os_unfair_lock_unlock(&client->lock);
}

void IOHIDEventSystemClientUnscheduleWithRunLoop(IOHIDEventSystemClientRef client, CFRunLoopRef runLoop, CFStringRef mode) {
	if (!runLoop || !mode)
		return;

	os_unfair_lock_lock(&client->lock);
	__IOHIDServiceDelivery *delivery = client->delivery;
	if (!delivery || delivery->runLoop != runLoop || !CFSetContainsValue(delivery->modes, mode)) {
		os_unfair_lock_unlock(&client->lock);
		return;
	}
	if (CFSetGetCount(delivery->modes) > 1) {
		CFRunLoopRemoveSource(runLoop, delivery->source, mode);
		CFSetRemoveValue(delivery->modes, mode);
		// Common modes and explicitly scheduled modes can overlap in CFRunLoop.
		CFSetApplyFunction(delivery->modes, __IOHIDServiceDeliveryAddMode, delivery);
		os_unfair_lock_unlock(&client->lock);
		return;
	}

	IOHIDManagerRef manager = client->manager;
	atomic_store(&delivery->cancelled, true);
	client->delivery = NULL;
	client->manager = NULL;
	os_unfair_lock_unlock(&client->lock);

	__IOHIDServiceDeliveryStop(manager, delivery);
	CFRelease(manager);
}

// Stub: does nothing; behaviour not established (the signature is not declared). No event system is reachable to dispatch to.

void IOHIDEventSystemClientDispatchEvent(void) {
	DARLING_STUB_LOG;
};
