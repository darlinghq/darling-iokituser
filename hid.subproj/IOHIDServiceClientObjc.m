//
//  IOHIDServiceClientObjc.m
//  iohidobjc
//
//  Created by dekom on 10/5/18.
//

#import <IOKit/hid/IOHIDServiceClient.h>
#import <IOKit/hid/IOHIDServiceClientPrivate.h>
#import <IOKit/IOKitLib.h>
#import "HIDServiceClientBase.h"

CFTypeID IOHIDServiceClientGetTypeID(void)
{
    return (CFTypeID)[HIDServiceClient self];
}

IOHIDServiceClientRef _IOHIDServiceClientCreatePrivate(CFAllocatorRef allocator __unused)
{
    return (__bridge IOHIDServiceClientRef)[[HIDServiceClient alloc] init];
}

IOHIDServiceClientRef _IOHIDServiceClientCreateWithDevice(IOHIDDeviceRef device)
{
    return (__bridge IOHIDServiceClientRef)[[HIDServiceClient alloc] initWithDevice:device];
}

CFTypeRef IOHIDServiceClientGetRegistryID(IOHIDServiceClientRef service)
{
    return [(__bridge HIDServiceClient *)service registryID];
}

boolean_t IOHIDServiceClientConformsTo(IOHIDServiceClientRef service, uint32_t usagePage, uint32_t usage)
{
    IOHIDDeviceRef device = [(__bridge HIDServiceClient *)service device];
    return device && IOHIDDeviceConformsTo(device, usagePage, usage);
}

CFTypeRef IOHIDServiceClientCopyProperty(IOHIDServiceClientRef service, CFStringRef key)
{
    IOHIDDeviceRef device = [(__bridge HIDServiceClient *)service device];
    if (!device)
        return NULL;

    return IORegistryEntryCreateCFProperty(IOHIDDeviceGetService(device), key, kCFAllocatorDefault, 0);
}

void IOHIDServiceClientRegisterRemovalCallback(IOHIDServiceClientRef service, IOHIDServiceClientCallback callback,
                                              void *target, void *refcon)
{
    [(__bridge HIDServiceClient *)service registerRemovalCallback:callback target:target refcon:refcon];
}

void _IOHIDServiceClientNotifyRemoval(IOHIDServiceClientRef service)
{
    [(__bridge HIDServiceClient *)service notifyRemoval];
}
