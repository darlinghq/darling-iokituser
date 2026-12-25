//
//  HIDServiceClientBase.h
//  iohidobjc
//
//  Created by dekom on 10/5/18.
//

#ifndef HIDServiceClientBase_h
#define HIDServiceClientBase_h

#if __OBJC__

#import <IOKit/hidobjc/HIDServiceClientIvar.h>
#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/hid/IOHIDDevice.h>
#import <IOKit/hid/IOHIDServiceClient.h>
#import <os/lock.h>
#import <objc/NSObject.h>

@interface HIDServiceClient : NSObject {
@protected
    HIDServiceClientStruct _client;
    IOHIDDeviceRef _device;
    os_unfair_lock _removalLock;
    CFMutableArrayRef _removalCallbacks;
    bool _removed;
}

- (instancetype)initWithDevice:(IOHIDDeviceRef)device;
- (CFTypeRef)registryID;
- (IOHIDDeviceRef)device;
- (void)registerRemovalCallback:(IOHIDServiceClientCallback)callback target:(void *)target refcon:(void *)refcon;
- (void)notifyRemoval;

@end

#endif /* __OBJC__ */

#endif /* HIDServiceClientBase_h */
