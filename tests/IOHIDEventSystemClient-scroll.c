/*
 * Copyright (C) 2026 Lubos Dolezel
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDEventSystemClient.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <stdatomic.h>
#include <stdio.h>

// The existing iokitd virtual pointer feed used by CoreGraphics. This fixture
// feeds the private guest's device without sending input to the host desktop.
enum {
    virtualFeedConnection = 0x46454544,
    postInputFrame = 0,
};

struct FeedValue {
    uint32_t page;
    uint32_t usage;
    int32_t value;
};

static char queueKey;

struct ScrollResult {
    uint64_t expectedID;
    dispatch_semaphore_t received;
    dispatch_semaphore_t filtered;
    atomic_uint axes;
    atomic_uint eventCount;
    atomic_uint lowerPriorityCount;
};

static void receivedEvent(void *target, void *refcon, void *sender, IOHIDEventRef event)
{
    struct ScrollResult *result = target;
    if (dispatch_get_specific(&queueKey) != &queueKey || !sender ||
        IOHIDEventGetType(event) != kIOHIDEventTypeScroll ||
        IOHIDEventGetSenderID(event) != result->expectedID ||
        IOHIDEventGetTimeStamp(event) == 0) {
        return;
    }

    CFTypeRef number = IOHIDServiceClientGetRegistryID((IOHIDServiceClientRef)sender);
    int64_t serviceID;
    if (!number || !CFNumberGetValue((CFNumberRef)number, kCFNumberSInt64Type, &serviceID) ||
        (uint64_t)serviceID != result->expectedID) {
        return;
    }

    double x = IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollX);
    double y = IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollY);
    atomic_fetch_add(&result->eventCount, 1);
    unsigned int axes = x == -2 && y == 0 ? 1 : (x == 0 && y == 3 ? 2 : 0);
    if ((atomic_fetch_or(&result->axes, axes) | axes) == 3)
        dispatch_semaphore_signal(result->received);
}

static boolean_t filterWheel(void *target, void *refcon, void *sender, IOHIDEventRef event)
{
    struct ScrollResult *result = target;
    if (dispatch_get_specific(&queueKey) == &queueKey && sender &&
        IOHIDEventGetType(event) == kIOHIDEventTypeScroll &&
        IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollX) != 0) {
        dispatch_semaphore_signal(result->filtered);
        return true;
    }
    return false;
}

static boolean_t observeFilteredWheel(void *target, void *refcon, void *sender, IOHIDEventRef event)
{
    struct ScrollResult *result = target;
    if (dispatch_get_specific(&queueKey) == &queueKey && sender &&
        IOHIDEventGetType(event) == kIOHIDEventTypeScroll &&
        IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollX) != 0)
        atomic_fetch_add(&result->lowerPriorityCount, 1);
    return false;
}

int main(void)
{
    CFMutableDictionaryRef matching = IOServiceMatching(kIOHIDDeviceKey);
    int usage = kHIDUsage_GD_Mouse;
    CFNumberRef mouse = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &usage);
    if (!matching || !mouse)
        return 1;

    CFDictionarySetValue(matching, CFSTR(kIOHIDPrimaryUsageKey), mouse);
    CFDictionarySetValue(matching, CFSTR("DarlingVirtualHIDFeed"), kCFBooleanTrue);
    CFRelease(mouse);
    io_service_t service = IOServiceGetMatchingService(kIOMasterPortDefault, matching);
    if (!service) {
        fputs("FAIL: no virtual HID pointer\n", stderr);
        return 1;
    }

    struct ScrollResult result = {
        .received = dispatch_semaphore_create(0),
        .filtered = dispatch_semaphore_create(0),
    };
    struct ScrollResult *context = &result;
    atomic_init(&result.axes, 0);
    atomic_init(&result.eventCount, 0);
    atomic_init(&result.lowerPriorityCount, 0);
    io_connect_t feed = IO_OBJECT_NULL;
    if (IORegistryEntryGetRegistryEntryID(service, &result.expectedID) != KERN_SUCCESS ||
        IOServiceOpen(service, mach_task_self(), virtualFeedConnection, &feed) != KERN_SUCCESS) {
        IOObjectRelease(service);
        fputs("FAIL: could not open the virtual pointer feed\n", stderr);
        return 1;
    }
    IOObjectRelease(service);

    IOHIDEventSystemClientRef client = IOHIDEventSystemClientCreateWithType(kCFAllocatorDefault,
        kIOHIDEventSystemClientTypeMonitor, NULL);
    CFMutableDictionaryRef deviceMatch = IORegistryEntryIDMatching(result.expectedID);
    if (!client || !deviceMatch)
        return 1;
    IOHIDEventSystemClientSetMatching(client, deviceMatch);
    CFRelease(deviceMatch);

    dispatch_queue_t queue = dispatch_queue_create("hid-wheel-test", DISPATCH_QUEUE_SERIAL);
    dispatch_queue_set_specific(queue, &queueKey, &queueKey, NULL);
    IOHIDEventSystemClientScheduleWithDispatchQueue(client, queue);
    dispatch_sync(queue, ^{
        IOHIDEventSystemClientRegisterEventCallback(client, receivedEvent, context, NULL);
        IOHIDEventSystemClientRegisterEventFilterCallback(client, observeFilteredWheel, context, NULL);
        IOHIDEventSystemClientRegisterEventFilterCallbackWithPriority(client, INT32_MAX, filterWheel, context, NULL);
    });

    const struct FeedValue filteredWheel = { kHIDPage_Consumer, kHIDUsage_Csmr_ACPan, 6 };
    kern_return_t posted = IOConnectCallStructMethod(feed, postInputFrame,
        &filteredWheel, sizeof(filteredWheel), NULL, NULL);
    kern_return_t filterPost = posted;
    bool filterCalled = posted == KERN_SUCCESS &&
        dispatch_semaphore_wait(result.filtered, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0;
    dispatch_sync(queue, ^{
        IOHIDEventSystemClientUnregisterEventFilterCallback(client, filterWheel, context, NULL);
    });
    unsigned int observedBeforeUnregister = atomic_load(&result.eventCount);
    unsigned int lowerBeforeUnregister = atomic_load(&result.lowerPriorityCount);
    bool filtered = filterCalled && observedBeforeUnregister == 0 && lowerBeforeUnregister == 0;

    const struct FeedValue wheel[] = {
        { kHIDPage_GenericDesktop, kHIDUsage_GD_Wheel, 3 },
        { kHIDPage_Consumer, kHIDUsage_Csmr_ACPan, -2 },
    };
    posted = IOConnectCallStructMethod(feed, postInputFrame, wheel, sizeof(wheel), NULL, NULL);
    bool passed = posted == KERN_SUCCESS &&
        dispatch_semaphore_wait(result.received, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0;
    dispatch_sync(queue, ^{
        IOHIDEventSystemClientUnregisterEventFilterCallback(client, observeFilteredWheel, context, NULL);
        IOHIDEventSystemClientUnregisterEventCallback(client, receivedEvent, context, NULL);
    });
    bool deliveredToLower = atomic_load(&result.lowerPriorityCount) == 1;
    IOHIDEventSystemClientCancel(client);
    dispatch_sync(queue, ^{});
    CFRelease(client);
    IOServiceClose(feed);
    dispatch_release(queue);
    dispatch_release(result.filtered);
    dispatch_release(result.received);

    if (!filtered) {
        fprintf(stderr, "FAIL: filter report returned %#x, filter called %d, observers called %u\n",
            filterPost, filterCalled, observedBeforeUnregister);
    }
    if (!passed || !deliveredToLower) {
        fprintf(stderr, "FAIL: unfiltered report returned %#x, validated axes %#x\n",
            posted, atomic_load(&result.axes));
    }
    if (passed && filtered && deliveredToLower)
        puts("PASS: HID wheel filters and callbacks");
    return passed && filtered && deliveredToLower ? 0 : 1;
}
