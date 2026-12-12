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

- (void)dealloc
{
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

