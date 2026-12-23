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
#include <limits.h>
#include <math.h>
#include <stddef.h>

static IOFixed scrollAxisToFixed(IOHIDFloat value)
{
    // The minimum signed 16.16 value is the reserved NaN representation.
    if (!(value > -32768.0 && value < 32768.0))
        return kIOFixedNaN;
    return CAST_DOUBLE_TO_FIXED(value);
}

// GUESS (XM2-02): what macOS stores for a value that its field cannot hold is unknown. The setters
// saturate at the 16.16 or CFIndex range, and integer members narrower than CFIndex keep the low bits.
// NaN stays NaN in a 16.16 field, as the IOHIDFamily conversion macros do, and is 0 in an integer field.
static IOFixed saturatedFixed(double value)
{
    double scaled = value * 65536.0;
    if (isnan(scaled))
        return kIOFixedNaN;
    // INT32_MIN is kIOFixedNaN, so the range is symmetric.
    if (scaled >= INT32_MAX)
        return INT32_MAX;
    if (scaled <= -INT32_MAX)
        return -INT32_MAX;
    return (IOFixed)scaled;
}

// The integer INT32_MIN stands for NaN, as in CAST_INTEGER_TO_FIXED.
static IOFixed saturatedFixedFromInteger(CFIndex value)
{
    return value == INT32_MIN ? kIOFixedNaN : saturatedFixed((double)value);
}

static CFIndex saturatedInteger(double value)
{
    if (isnan(value))
        return 0;
    if (value >= (double)LONG_MAX)
        return LONG_MAX;
    if (value <= (double)LONG_MIN)
        return LONG_MIN;
    return (CFIndex)value;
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

// The event's data if the field belongs to its type and the data is large enough for it, else NULL.
// GUESS (XM2-02): children are not searched and other types' fields are ignored; macOS may differ.
// The darling_ prefix keeps these apart from the HIDFramework category, which calls the C functions.
- (IOHIDEventData *)darling_eventDataForField:(IOHIDEventField)field
{
    IOHIDEventData *data = _event.eventData;
    IOHIDEventType type = IOHIDEventFieldEventType(field);
    if (!data || data->type != type)
        return NULL;

    size_t minimumSize = 0;
    IOHIDEventGetSize(type, minimumSize);
    if (!minimumSize || data->size < minimumSize)
        return NULL;

    // These two fields move a whole CFIndex to or from the bytes that follow the struct.
    size_t payload = field == kIOHIDEventFieldVendorDefinedData ? offsetof(IOHIDVendorDefinedEventData, data) :
        field == kIOHIDEventFieldUnicodePayload ? offsetof(IOHIDUnicodeEventData, payload) : 0;
    if (payload && data->size < payload + sizeof(CFIndex))
        return NULL;
    return data;
}

- (double)doubleValueForField:(IOHIDEventField)field
{
    IOHIDEventData *data = [self darling_eventDataForField:field];
    double value = 0.0;
    if (data) {
        switch (data->type) {
            IOHIDEventGetDoubleFieldsMacro(data, field);
        }
    }
    return value;
}

// A few members are doubles, and converting NaN or a huge one to an integer is undefined.
#pragma push_macro("CAST_DOUBLE_TO_INTEGER")
#undef CAST_DOUBLE_TO_INTEGER
#define CAST_DOUBLE_TO_INTEGER(value) saturatedInteger(value)

- (CFIndex)darling_integerValueForField:(IOHIDEventField)field
{
    IOHIDEventData *data = [self darling_eventDataForField:field];
    CFIndex value = 0;
    if (data) {
        switch (data->type) {
            IOHIDEventGetIntegerFieldsMacro(data, field);
        }
    }
    return value;
}

#pragma pop_macro("CAST_DOUBLE_TO_INTEGER")

// The setter macros apply typeof to bit-fields, which clang rejects. Take the promoted type instead
// (the assignment still converts it to the member's type), but keep bool, so nonzero stays true.
// Their conversions from double, and to 16.16, are undefined or wrap out of range, so replace those too.
#pragma push_macro("typeof")
#pragma push_macro("CAST_DOUBLE_TO_FIXED")
#pragma push_macro("CAST_INTEGER_TO_FIXED")
#pragma push_macro("CAST_DOUBLE_TO_INTEGER")
#define typeof(member) __typeof__(_Generic((member), _Bool: (_Bool)0, default: (member) + 0))
#undef CAST_DOUBLE_TO_FIXED
#define CAST_DOUBLE_TO_FIXED(value) saturatedFixed(value)
#undef CAST_INTEGER_TO_FIXED
#define CAST_INTEGER_TO_FIXED(value) saturatedFixedFromInteger(value)
#undef CAST_DOUBLE_TO_INTEGER
#define CAST_DOUBLE_TO_INTEGER(value) saturatedInteger(value)

- (void)darling_setDoubleValue:(double)value forField:(IOHIDEventField)field
{
    IOHIDEventData *data = [self darling_eventDataForField:field];
    if (data) {
        switch (data->type) {
            IOHIDEventSetDoubleFieldsMacro(data, field);
        }
    }
}

- (void)darling_setIntegerValue:(CFIndex)value forField:(IOHIDEventField)field
{
    IOHIDEventData *data = [self darling_eventDataForField:field];
    if (data) {
        switch (data->type) {
            IOHIDEventSetIntegerFieldsMacro(data, field);
        }
    }
}

#pragma pop_macro("CAST_DOUBLE_TO_INTEGER")
#pragma pop_macro("CAST_INTEGER_TO_FIXED")
#pragma pop_macro("CAST_DOUBLE_TO_FIXED")
#pragma pop_macro("typeof")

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
