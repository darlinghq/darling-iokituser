/*
 * Copyright (C) 2026 Lubos Dolezel
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

// Publish a disposable uinput mouse named "Darling Service Removal Probe"
// and remove it when ready-for-removal is printed. The runloop argument
// selects CFRunLoop delivery. The default tests dispatch-queue delivery.
#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDEventSystemClient.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <stdio.h>
#include <string.h>

static char queueKey;
static int matchTag, copyTag;

struct Observer {
    IOHIDEventSystemClientRef client;
    IOHIDServiceClientRef service;
    dispatch_semaphore_t done;
    CFRunLoopRef runLoop;
    CFStringRef mode;
    uint64_t registryID;
    unsigned matchRemovals;
    unsigned copyRemovals;
    bool valid;
};

static bool onScheduler(struct Observer *observer)
{
    if (!observer->runLoop)
        return dispatch_get_specific(&queueKey) == &queueKey;

    CFStringRef mode = CFRunLoopCopyCurrentMode(observer->runLoop);
    bool valid = CFRunLoopGetCurrent() == observer->runLoop && mode && CFEqual(mode, observer->mode);
    if (mode)
        CFRelease(mode);
    return valid;
}

static void removed(void *target, void *refcon, IOHIDServiceClientRef service)
{
    struct Observer *observer = target;
    observer->valid &= onScheduler(observer) && service == observer->service;
    IOHIDServiceClientRef present = IOHIDEventSystemClientCopyServiceForRegistryID(observer->client, observer->registryID);
    observer->valid &= present == NULL;
    if (present)
        CFRelease(present);
    if (refcon == &matchTag)
        observer->matchRemovals++;
    else if (refcon == &copyTag)
        observer->copyRemovals++;
    else
        observer->valid = false;

    if (observer->matchRemovals + observer->copyRemovals == 2) {
        if (observer->runLoop)
            CFRunLoopStop(observer->runLoop);
        else
            dispatch_semaphore_signal(observer->done);
    }
}

static void matched(void *target, void *refcon, IOHIDServiceClientRef service)
{
    struct Observer *observer = target;
    if (observer->service)
        return;

    observer->valid = onScheduler(observer);
    observer->service = (IOHIDServiceClientRef)CFRetain(service);
    IOHIDServiceClientRegisterRemovalCallback(service, removed, observer, &matchTag);

    CFNumberRef registryID = (CFNumberRef)IOHIDServiceClientGetRegistryID(service);
    int64_t value;
    if (registryID && CFNumberGetValue(registryID, kCFNumberSInt64Type, &value)) {
        observer->registryID = (uint64_t)value;
        IOHIDServiceClientRef copy = IOHIDEventSystemClientCopyServiceForRegistryID(observer->client, observer->registryID);
        observer->valid &= copy == service;
        if (copy) {
            IOHIDServiceClientRegisterRemovalCallback(copy, removed, observer, &copyTag);
            CFRelease(copy);
        }
    } else {
        observer->valid = false;
    }

    puts("ready-for-removal");
    fflush(stdout);
}

int main(int argc, char **argv)
{
    bool useRunLoop = argc == 2 && strcmp(argv[1], "runloop") == 0;
    struct Observer observer = {0};
    observer.client = IOHIDEventSystemClientCreateSimpleClient(kCFAllocatorDefault);
    if (!observer.client)
        return 2;

    const void *key = CFSTR(kIOHIDProductKey);
    const void *value = CFSTR("Darling Service Removal Probe");
    CFDictionaryRef matching = CFDictionaryCreate(kCFAllocatorDefault, &key, &value, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!matching)
        return 2;
    IOHIDEventSystemClientSetMatching(observer.client, matching);
    CFRelease(matching);
    IOHIDEventSystemClientRegisterDeviceMatchingCallback(observer.client, matched, &observer, NULL);

    dispatch_queue_t queue = NULL;
    bool completed;
    if (useRunLoop) {
        observer.runLoop = CFRunLoopGetCurrent();
        observer.mode = CFSTR("DarlingHIDRemovalTest");
        IOHIDEventSystemClientScheduleWithRunLoop(observer.client, observer.runLoop, observer.mode);
        completed = CFRunLoopRunInMode(observer.mode, 15, false) == kCFRunLoopRunStopped;
    } else {
        queue = dispatch_queue_create("hid-removal-test", DISPATCH_QUEUE_SERIAL);
        observer.done = dispatch_semaphore_create(0);
        dispatch_queue_set_specific(queue, &queueKey, &queueKey, NULL);
        IOHIDEventSystemClientScheduleWithDispatchQueue(observer.client, queue);
        completed = dispatch_semaphore_wait(observer.done, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC)) == 0;
    }

    IOHIDEventSystemClientCancel(observer.client);
    if (queue)
        dispatch_sync(queue, ^{});
    bool passed = completed && observer.valid && observer.matchRemovals == 1 && observer.copyRemovals == 1;
    printf("%s: HID service removal match=%u copy=%u correct scheduler and identity=%d\n",
        passed ? "PASS" : "FAIL", observer.matchRemovals, observer.copyRemovals, observer.valid);
    if (observer.service)
        CFRelease(observer.service);
    if (queue) {
        dispatch_release(observer.done);
        dispatch_release(queue);
    }
    CFRelease(observer.client);
    return passed ? 0 : 1;
}
