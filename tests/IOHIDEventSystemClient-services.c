/*
 * Copyright (C) 2026 Lubos Dolezel
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDEventSystemClient.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>

static char queueKey;

struct MatchResult {
    dispatch_semaphore_t received;
    int64_t expectedID;
    atomic_bool valid;
};

static void serviceMatched(void *target, void *refcon, IOHIDServiceClientRef service)
{
    struct MatchResult *result = target;
    CFTypeRef number = IOHIDServiceClientGetRegistryID(service);
    int64_t value;
    if (dispatch_get_specific(&queueKey) == &queueKey && number &&
        CFNumberGetValue((CFNumberRef)number, kCFNumberSInt64Type, &value) &&
        value == result->expectedID) {
        atomic_store(&result->valid, true);
    }
    dispatch_semaphore_signal(result->received);
}

int main(void)
{
    IOHIDEventSystemClientRef client = IOHIDEventSystemClientCreateWithType(kCFAllocatorDefault,
        kIOHIDEventSystemClientTypeMonitor, NULL);
    if (!client)
        return 1;

    CFArrayRef services = IOHIDEventSystemClientCopyServices(client);
    if (!services || CFArrayGetCount(services) == 0) {
        fputs("FAIL: no HID services in the input-device fixture\n", stderr);
        return 1;
    }

    IOHIDServiceClientRef service = (IOHIDServiceClientRef)CFArrayGetValueAtIndex(services, 0);
    CFTypeRef number = IOHIDServiceClientGetRegistryID(service);
    int64_t registryID;
    if (!number || CFGetTypeID(number) != CFNumberGetTypeID() ||
        !CFNumberGetValue((CFNumberRef)number, kCFNumberSInt64Type, &registryID))
        return 1;
    CFRelease(services);

    io_service_t device = IOServiceGetMatchingService(kIOMasterPortDefault, IORegistryEntryIDMatching((uint64_t)registryID));
    if (!device || !IOObjectConformsTo(device, "IOHIDDevice"))
        return 1;
    IOObjectRelease(device);

    IOHIDServiceClientRef found = IOHIDEventSystemClientCopyServiceForRegistryID(client, (uint64_t)registryID);
    if (!found || CFGetTypeID(found) != IOHIDServiceClientGetTypeID())
        return 1;

    CFMutableDictionaryRef oneService = IORegistryEntryIDMatching((uint64_t)registryID);
    if (!oneService)
        return 1;
    IOHIDEventSystemClientSetMatching(client, oneService);
    CFRelease(oneService);

    dispatch_queue_t queue = dispatch_queue_create("hid-event-client-test", DISPATCH_QUEUE_SERIAL);
    struct MatchResult result = { .received = dispatch_semaphore_create(0), .expectedID = registryID };
    atomic_init(&result.valid, false);
    dispatch_queue_set_specific(queue, &queueKey, &queueKey, NULL);
    IOHIDEventSystemClientRegisterDeviceMatchingCallback(client, serviceMatched, &result, NULL);
    IOHIDEventSystemClientScheduleWithDispatchQueue(client, queue);
    bool matched = dispatch_semaphore_wait(result.received, dispatch_time(DISPATCH_TIME_NOW,
        5 * NSEC_PER_SEC)) == 0 && atomic_load(&result.valid);

    CFArrayRef matching = CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
    IOHIDEventSystemClientSetMatchingMultiple(client, matching);
    CFRelease(matching);
    services = IOHIDEventSystemClientCopyServices(client);
    IOHIDServiceClientRef excluded = IOHIDEventSystemClientCopyServiceForRegistryID(client, (uint64_t)registryID);
    bool empty = services && CFArrayGetCount(services) == 0 && !excluded;
    if (excluded)
        CFRelease(excluded);
    if (services)
        CFRelease(services);
    IOHIDEventSystemClientCancel(client);
    dispatch_sync(queue, ^{});
    dispatch_release(result.received);
    dispatch_release(queue);
    CFRelease(client);

    // Holding a service reference keeps its identity alive after releasing the client.
    int64_t retainedID;
    bool usable = CFNumberGetValue((CFNumberRef)IOHIDServiceClientGetRegistryID(found),
        kCFNumberSInt64Type, &retainedID) && retainedID == registryID;
    CFRelease(found);

    if (!matched)
        fputs("FAIL: no matching service callback on the requested queue\n", stderr);
    if (!empty || !usable)
        fputs("FAIL: HID service matching or registry identity\n", stderr);
    if (matched && empty && usable)
        puts("PASS: HID service dispatch, matching and registry identity");
    return matched && empty && usable ? 0 : 1;
}
