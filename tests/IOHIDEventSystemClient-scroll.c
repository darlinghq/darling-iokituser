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
    atomic_uint axes;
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
    unsigned int axes = x == -2 && y == 0 ? 1 : (x == 0 && y == 3 ? 2 : 0);
    if ((atomic_fetch_or(&result->axes, axes) | axes) == 3)
        dispatch_semaphore_signal(result->received);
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

    struct ScrollResult result = { .received = dispatch_semaphore_create(0) };
    atomic_init(&result.axes, 0);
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
    IOHIDEventSystemClientRegisterEventCallback(client, receivedEvent, &result, NULL);
    IOHIDEventSystemClientScheduleWithDispatchQueue(client, queue);

    const struct FeedValue wheel[] = {
        { kHIDPage_GenericDesktop, kHIDUsage_GD_Wheel, 3 },
        { kHIDPage_Consumer, kHIDUsage_Csmr_ACPan, -2 },
    };
    kern_return_t posted = IOConnectCallStructMethod(feed, postInputFrame, wheel, sizeof(wheel), NULL, NULL);
    bool passed = posted == KERN_SUCCESS &&
        dispatch_semaphore_wait(result.received, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0;
    IOHIDEventSystemClientCancel(client);
    dispatch_sync(queue, ^{});
    CFRelease(client);
    IOServiceClose(feed);
    dispatch_release(queue);
    dispatch_release(result.received);

    puts(passed ? "PASS: virtual wheel input reached the HID event client" :
        "FAIL: missing HID wheel event or incorrect sender, axes, or queue");
    return passed ? 0 : 1;
}
