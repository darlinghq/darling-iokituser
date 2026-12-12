/*
 * Copyright (C) 2026 Lubos Dolezel
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDEventSystemClient.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <stdio.h>

enum { virtualFeedConnection = 0x46454544, postInputFrame = 0 };

struct FeedValue {
    uint32_t page;
    uint32_t usage;
    int32_t value;
};

struct Observer {
    CFRunLoopRef loop;
    CFStringRef mode;
    CFIndex matches;
    CFIndex events;
    int lastDelta;
    bool correctRunLoop;
};

static void checkRunLoop(struct Observer *observer)
{
    CFStringRef currentMode = CFRunLoopCopyCurrentMode(observer->loop);
    observer->correctRunLoop &= CFRunLoopGetCurrent() == observer->loop &&
        currentMode && CFEqual(currentMode, observer->mode);
    if (currentMode)
        CFRelease(currentMode);
}

static void matched(void *target, void *refcon, IOHIDServiceClientRef service)
{
    struct Observer *observer = target;
    checkRunLoop(observer);
    observer->matches++;
}

static void wheel(void *target, void *refcon, void *sender, IOHIDEventRef event)
{
    struct Observer *observer = target;
    if (IOHIDEventGetType(event) == kIOHIDEventTypeScroll) {
        checkRunLoop(observer);
        observer->lastDelta = (int)IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollY);
        observer->events++;
    }
}

static bool postWheel(io_connect_t feed, int delta)
{
    const struct FeedValue wheel = {kHIDPage_GenericDesktop, kHIDUsage_GD_Wheel, delta};
    return IOConnectCallStructMethod(feed, postInputFrame, &wheel, sizeof(wheel), NULL, NULL) == KERN_SUCCESS;
}

static bool runUntil(CFStringRef mode, const CFIndex *count, CFIndex expected)
{
    CFAbsoluteTime deadline = CFAbsoluteTimeGetCurrent() + 5.0;
    while (*count < expected) {
        CFTimeInterval remaining = deadline - CFAbsoluteTimeGetCurrent();
        if (remaining <= 0.0 || CFRunLoopRunInMode(mode, remaining, true) == kCFRunLoopRunFinished)
            break;
    }
    return *count == expected;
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
    uint64_t id;
    io_connect_t feed = IO_OBJECT_NULL;
    if (!service || IORegistryEntryGetRegistryEntryID(service, &id) != KERN_SUCCESS ||
        IOServiceOpen(service, mach_task_self(), virtualFeedConnection, &feed) != KERN_SUCCESS) {
        fputs("FAIL: could not open the virtual pointer feed\n", stderr);
        return 1;
    }
    IOObjectRelease(service);

    struct Observer observer = {
        .loop = CFRunLoopGetCurrent(),
        .mode = CFSTR("DarlingHIDRunLoopTest"),
        .correctRunLoop = true,
    };
    IOHIDEventSystemClientRef client = IOHIDEventSystemClientCreateWithType(kCFAllocatorDefault,
        kIOHIDEventSystemClientTypeMonitor, NULL);
    CFMutableDictionaryRef match = IORegistryEntryIDMatching(id);
    if (!client || !match)
        return 1;
    IOHIDEventSystemClientSetMatching(client, match);
    CFRelease(match);
    IOHIDEventSystemClientRegisterDeviceMatchingCallback(client, matched, &observer, NULL);
    IOHIDEventSystemClientRegisterEventCallback(client, wheel, &observer, NULL);
    IOHIDEventSystemClientScheduleWithRunLoop(client, observer.loop, observer.mode);
    IOHIDEventSystemClientUnscheduleWithRunLoop(client, observer.loop, kCFRunLoopDefaultMode);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, false);
    bool passed = observer.matches == 0 && runUntil(observer.mode, &observer.matches, 1) &&
        postWheel(feed, 3) && runUntil(observer.mode, &observer.events, 1) && observer.lastDelta == 3;

    CFStringRef firstMode = observer.mode;
    CFStringRef alternateMode = CFSTR("DarlingHIDRunLoopAlternateTest");
    IOHIDEventSystemClientScheduleWithRunLoop(client, observer.loop, alternateMode);
    IOHIDEventSystemClientScheduleWithRunLoop(client, observer.loop, alternateMode);
    match = IORegistryEntryIDMatching(id);
    if (!match)
        return 1;
    IOHIDEventSystemClientSetMatching(client, match);
    CFRelease(match);

    observer.mode = alternateMode;
    passed &= runUntil(alternateMode, &observer.matches, 2) &&
        postWheel(feed, 5) && runUntil(alternateMode, &observer.events, 2) && observer.lastDelta == 5;
    CFRunLoopRunInMode(firstMode, 0.02, false);
    passed &= observer.events == 2;

    IOHIDEventSystemClientUnscheduleWithRunLoop(client, observer.loop, alternateMode);
    passed &= CFRunLoopRunInMode(alternateMode, 0.02, false) == kCFRunLoopRunFinished;
    observer.mode = firstMode;
    passed &= postWheel(feed, 6) && runUntil(firstMode, &observer.events, 3) && observer.lastDelta == 6;

    IOHIDEventSystemClientUnscheduleWithRunLoop(client, observer.loop, firstMode);
    passed &= postWheel(feed, 7);
    passed &= CFRunLoopRunInMode(firstMode, 0.05, false) == kCFRunLoopRunFinished && observer.events == 3;

    observer.mode = CFSTR("DarlingHIDRunLoopRescheduleTest");
    IOHIDEventSystemClientScheduleWithRunLoop(client, observer.loop, observer.mode);
    passed &= runUntil(observer.mode, &observer.matches, 3) &&
        postWheel(feed, -2) && runUntil(observer.mode, &observer.events, 4) && observer.lastDelta == -2;
    CFRunLoopAddCommonMode(observer.loop, observer.mode);
    IOHIDEventSystemClientScheduleWithRunLoop(client, observer.loop, kCFRunLoopCommonModes);
    IOHIDEventSystemClientUnscheduleWithRunLoop(client, observer.loop, observer.mode);
    passed &= postWheel(feed, 8) &&
        runUntil(observer.mode, &observer.events, 5) && observer.lastDelta == 8;

    IOHIDEventSystemClientScheduleWithRunLoop(client, observer.loop, observer.mode);
    IOHIDEventSystemClientUnscheduleWithRunLoop(client, observer.loop, kCFRunLoopCommonModes);
    passed &= postWheel(feed, 9) &&
        runUntil(observer.mode, &observer.events, 6) && observer.lastDelta == 9;

    IOHIDEventSystemClientCancel(client);
    CFRelease(client);
    IOServiceClose(feed);

    if (passed && observer.correctRunLoop) {
        puts("PASS: HID run-loop matching, wheel events and multiple modes");
        return 0;
    }
    fprintf(stderr, "FAIL: matches=%ld events=%ld delta=%d correct mode=%d\n",
        (long)observer.matches, (long)observer.events, observer.lastDelta, observer.correctRunLoop);
    return 1;
}
