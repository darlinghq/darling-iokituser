/*
 * Copyright (C) 2026 Lubos Dolezel
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDEventSystemClient.h>
#include <stdbool.h>
#include <stdio.h>

int main(void)
{
    IOHIDEventSystemClientRef client = IOHIDEventSystemClientCreateSimpleClient(kCFAllocatorDefault);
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
    CFRelease(client);

    // Holding a service reference keeps its identity alive after releasing the client.
    int64_t retainedID;
    bool usable = CFNumberGetValue((CFNumberRef)IOHIDServiceClientGetRegistryID(found),
        kCFNumberSInt64Type, &retainedID) && retainedID == registryID;
    CFRelease(found);

    puts(empty && usable ? "PASS: HID service matching and registry identity" :
        "FAIL: HID service matching or registry identity");
    return empty && usable ? 0 : 1;
}
