/*
 * Copyright (C) 2026 Darling Developers
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// IOHIDEventSystemClientRegisterEventBlock and UnscheduleFromDispatchQueue, which FaceTime imports. In Darling the events come
// from iokitd's virtual pointer, on macOS (the test also passes on 26.7.3) from posted keys.
// Build: clang -fobjc-arc IOHIDEventSystemClient-block.m -framework Foundation -framework IOKit

#import <Foundation/Foundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <IOKit/hidsystem/IOHIDEventSystemClient.h>
#include <IOKit/hidsystem/IOHIDServiceClient.h>

typedef struct __IOHIDEvent *EventRef;
typedef void (^EventBlock)(void *target, void *refcon, void *sender, EventRef event);
IOHIDEventSystemClientRef IOHIDEventSystemClientCreateWithType(CFAllocatorRef allocator, uint32_t type, CFDictionaryRef attributes);
void IOHIDEventSystemClientRegisterEventBlock(IOHIDEventSystemClientRef client, EventBlock block, void *target, void *refcon);
void IOHIDEventSystemClientScheduleWithDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue);
void IOHIDEventSystemClientUnscheduleFromDispatchQueue(IOHIDEventSystemClientRef client, dispatch_queue_t queue);
CFTypeID IOHIDEventGetTypeID(void);

enum { clientTypeMonitor = 1, virtualFeedConnection = 0x46454544, postInputFrame = 0 };

static int failures;
#define CHECK(condition) do { if (!(condition)) { printf("FAIL line %d: %s\n", __LINE__, #condition); failures++; } } while (0)

static dispatch_semaphore_t released;

@interface Captured : NSObject
@end
@implementation Captured
- (void)dealloc { dispatch_semaphore_signal(released); }
@end

static bool signalled(dispatch_semaphore_t semaphore, double seconds) {
    return dispatch_semaphore_wait(semaphore, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC))) == 0;
}

static io_connect_t connection;
static bool virtualPointer;

static bool openConnection(void) {
    // Darling has a virtual keyboard too, which has no wheel
    NSDictionary *pointer = @{ @"IOProviderClass": @"IOHIDDevice", @"PrimaryUsage": @2, @"DarlingVirtualHIDFeed": @YES };
    io_service_t service = IOServiceGetMatchingService(0, CFBridgingRetain(pointer));
    // macOS ignores the last key and finds any pointer
    virtualPointer = service && CFBridgingRelease(IORegistryEntryCreateCFProperty(service, CFSTR("DarlingVirtualHIDFeed"), NULL, 0));
    if (!virtualPointer)
        service = IOServiceGetMatchingService(0, IOServiceMatching("IOHIDSystem"));
    return service && IOServiceOpen(service, mach_task_self(), virtualPointer ? virtualFeedConnection : kIOHIDParamConnectType,
        &connection) == KERN_SUCCESS;
}

static bool sendEvent(void) {
    if (virtualPointer) {
        static int32_t delta; // the device drops a frame that equals the last one, also of an earlier run
        delta = delta ? delta + 1 : 1 + (int32_t)arc4random_uniform(100);
        const struct { uint32_t page, usage; int32_t value; } wheel = { 1, 0x38, delta };
        return IOConnectCallStructMethod(connection, postInputFrame, &wheel, sizeof(wheel), NULL, NULL) == KERN_SUCCESS;
    }
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NXEventData key = { .key.keyCode = 0x40 }; // F17
    IOGPoint point = { 0, 0 };
    return IOHIDPostEvent(connection, NX_KEYDOWN, point, &key, kNXEventDataVersion, 0, 0) == KERN_SUCCESS &&
        IOHIDPostEvent(connection, NX_KEYUP, point, &key, kNXEventDataVersion, 0, 0) == KERN_SUCCESS;
}

int main(void) {
    released = dispatch_semaphore_create(0);
    dispatch_semaphore_t called = dispatch_semaphore_create(0);
    dispatch_queue_t queue = dispatch_queue_create("hid-block-test", DISPATCH_QUEUE_SERIAL);
    IOHIDEventSystemClientRef client = IOHIDEventSystemClientCreateWithType(NULL, clientTypeMonitor, NULL);
    CHECK(client != NULL);
    CHECK(openConnection());

    @autoreleasepool {
        Captured *captured = [Captured new];
        IOHIDEventSystemClientRegisterEventBlock(client, ^(void *target, void *refcon, void *sender, EventRef event) {
            CHECK(captured && target == (void *)0x1111 && refcon == (void *)0x2222);
            CHECK(sender && CFGetTypeID(sender) == IOHIDServiceClientGetTypeID());
            CHECK(event && CFGetTypeID(event) == IOHIDEventGetTypeID());
            dispatch_semaphore_signal(called);
        }, (void *)0x1111, (void *)0x2222);
    }
    IOHIDEventSystemClientScheduleWithDispatchQueue(client, queue);
    [NSThread sleepForTimeInterval:1]; // until the devices are there
    CHECK(sendEvent());
    CHECK(signalled(called, 5));
    CHECK(!signalled(released, 0));

    IOHIDEventSystemClientUnscheduleFromDispatchQueue(client, queue);
    IOHIDEventSystemClientUnscheduleFromDispatchQueue(client, queue);
    [NSThread sleepForTimeInterval:0.5];
    while (signalled(called, 0))
        ;
    CHECK(sendEvent());
    CHECK(!signalled(called, 1));
    CFRelease(client);
    CHECK(signalled(released, 5));

    puts(failures ? "FAILED" : "PASS");
    return failures != 0;
}
