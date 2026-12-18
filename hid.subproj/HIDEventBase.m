//
//  HIDEventBase.m
//  iohidobjc
//
//  Created by dekom on 9/11/18.
//

#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/hid/IOHIDEventPrivate.h>
#import <IOKit/hid/IOHIDEventData.h>
#import <IOKit/hid/IOHIDLibPrivate.h>
#import "HIDEventBasePrivate.h"
#include <math.h>

static IOFixed scrollAxisToFixed(IOHIDFloat value)
{
    // The minimum signed 16.16 value is the reserved NaN representation.
    if (!(value > -32768.0 && value < 32768.0))
        return kIOFixedNaN;
    return CAST_DOUBLE_TO_FIXED(value);
}

@implementation HIDEvent

- (CFTypeID)_cfTypeID {
    return IOHIDEventGetTypeID();
}

- (instancetype)initWithSize:(NSUInteger)size
                        type:(IOHIDEventType)type
                   timestamp:(uint64_t)timestamp
                     options:(uint32_t)options
{
    self = [super init];
    
    if (!self)
        return nil;
    if (size < sizeof(IOHIDEventData) || size > UINT32_MAX) {
        [self release];
        return nil;
    }
    
    _event.eventData = (IOHIDEventData *)malloc(size);
    if (_event.eventData == NULL) {
        [self release];
        return nil;
    }
    
    bzero(_event.eventData, size);
    
    _event.timeStamp = timestamp;
    _event.options = options;
    _event.typeMask = IOHIDEventTypeMask(type);
    _event.eventData->type = type;
    _event.eventData->size = (uint32_t)size;
    _event.eventData->options = options;
    
    return self;
}

- (double)doubleValueForField:(IOHIDEventField)field
{
    IOHIDEventData *data = _event.eventData;
    IOHIDEventType type = IOHIDEventFieldEventType(field);
    if (!data || data->type != type)
        return 0.0;

    size_t minimumSize = 0;
    IOHIDEventGetSize(type, minimumSize);
    if (!minimumSize || data->size < minimumSize)
        return 0.0;

    double value = 0.0;
    switch (type) {
        IOHIDEventGetDoubleFieldsMacro(data, field);
    }
    return value;
}

- (IOOptionBits)eventFlags
{
    return _event.eventData ? _event.eventData->options : 0;
}

- (void)setEventFlags:(IOOptionBits)flags
{
    if (!_event.eventData)
        return;
    _event.options = flags;
    _event.eventData->options = flags;
}

- (IOHIDEventType)eventType
{
    return _event.eventData ? _event.eventData->type : kIOHIDEventTypeNULL;
}

- (uint64_t)eventTimeStamp
{
    return _event.timeStamp;
}

- (IOHIDEventSenderID)eventSenderID
{
    return _event.senderID;
}

- (void)setEventSenderID:(IOHIDEventSenderID)senderID
{
    _event.senderID = senderID;
}

- (void)setScrollX:(IOHIDFloat)x y:(IOHIDFloat)y z:(IOHIDFloat)z
{
    IOHIDScrollEventData *data = (IOHIDScrollEventData *)_event.eventData;
    data->position.x = scrollAxisToFixed(x);
    data->position.y = scrollAxisToFixed(y);
    data->position.z = scrollAxisToFixed(z);
}

- (void)dealloc
{
    if (_event.eventData) {
        free(_event.eventData);
    }
    
    if (_event.children) {
        CFIndex count = CFArrayGetCount(_event.children);
        
        for (CFIndex i = 0; i < count; i++) {
            HIDEvent *event;
            
            event = (__bridge HIDEvent *)CFArrayGetValueAtIndex(_event.children, i);
            if (event) {
                event->_event.parent = NULL;
            }
        }
        CFRelease(_event.children);
    }
    
    if (_event.attributeData) {
        free(_event.attributeData);
    }
    
    if (_event.sender) {
        CFRelease(_event.sender);
    }
    
    if (_event.attachments) {
        CFRelease(_event.attachments);
    }
    
    [super dealloc];
}

- (NSString *)description
{
    NSString *desc = (__bridge NSString *)IOHIDEventCopyDescription(
                                                (__bridge IOHIDEventRef)self);
    return [desc autorelease];
}

@end
