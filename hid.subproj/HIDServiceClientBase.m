//
//  HIDServiceClientBase.m
//  iohidobjc
//
//  Created by dekom on 10/5/18.
//

#import "IOHIDServiceClientPrivate.h"
#import "HIDServiceClientBase.h"
#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/IOKitLib.h>

struct HIDServiceRemovalCallback {
    IOHIDServiceClientCallback function;
    void *target;
    void *refcon;
};

@implementation HIDServiceClient

- (CFTypeID)_cfTypeID {
    return IOHIDServiceClientGetTypeID();
}

- (instancetype)initWithDevice:(IOHIDDeviceRef)device
{
    self = [super init];
    if (!self)
        return nil;

    uint64_t registryID;
    if (IORegistryEntryGetRegistryEntryID(IOHIDDeviceGetService(device), &registryID) != KERN_SUCCESS) {
        [self release];
        return nil;
    }

    _client.serviceID = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &registryID);
    if (!_client.serviceID) {
        [self release];
        return nil;
    }

    _device = (IOHIDDeviceRef)CFRetain(device);
    return self;
}

- (CFTypeRef)registryID
{
    return _client.serviceID;
}

- (IOHIDDeviceRef)device
{
    return _device;
}

- (void)registerRemovalCallback:(IOHIDServiceClientCallback)callback target:(void *)target refcon:(void *)refcon
{
    if (!callback)
        return;

    struct HIDServiceRemovalCallback registration = {callback, target, refcon};
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, (const UInt8 *)&registration, sizeof(registration));
    if (!data)
        return;

    os_unfair_lock_lock(&_removalLock);
    if (!_removed) {
        if (!_removalCallbacks)
            _removalCallbacks = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
        if (_removalCallbacks)
            CFArrayAppendValue(_removalCallbacks, data);
    }
    os_unfair_lock_unlock(&_removalLock);
    CFRelease(data);
}

- (void)notifyRemoval
{
    os_unfair_lock_lock(&_removalLock);
    _removed = true;
    CFArrayRef callbacks = _removalCallbacks;
    _removalCallbacks = NULL;
    os_unfair_lock_unlock(&_removalLock);
    if (!callbacks)
        return;

    for (CFIndex index = 0, count = CFArrayGetCount(callbacks); index < count; index++) {
        struct HIDServiceRemovalCallback entry;
        CFDataRef data = CFArrayGetValueAtIndex(callbacks, index);
        CFDataGetBytes(data, CFRangeMake(0, sizeof(entry)), (UInt8 *)&entry);
        entry.function(entry.target, entry.refcon, (__bridge IOHIDServiceClientRef)self);
    }
    CFRelease(callbacks);
}

- (void)dealloc
{
    if (_removalCallbacks)
        CFRelease(_removalCallbacks);
    if (_device)
        CFRelease(_device);
    if (_client.serviceID)
        CFRelease(_client.serviceID);
    [super dealloc];
}

- (NSString *)description
{
    NSString *desc =  (__bridge NSString *)IOHIDServiceClientCopyDescription(
                                        (__bridge IOHIDServiceClientRef)self);
    return [desc autorelease];
}

@end

