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

// QUIRK: a double too large for a 16.16 field is stored as INT32_MAX, but one of -32768 or less, like
// NaN, as kIOFixedNaN (INT32_MIN). Others are truncated toward zero. Not documented.
// Evidence: guest probe G-XM02 of Apple's IOKit. The exact INT32_MAX is inferred: the probe shows 32768
// printed with %g and 32767 as an integer. Test: tests/hid-event-setters.m.
static IOFixed fixedFromDouble(double value)
{
    double scaled = value * 65536.0;
    if (isnan(scaled) || scaled <= INT32_MIN)
        return kIOFixedNaN;
    return scaled >= INT32_MAX ? INT32_MAX : (IOFixed)scaled;
}

// As CAST_INTEGER_TO_FIXED (the low 32 bits, INT32_MIN is NaN, the shift wraps), without its signed overflow.
static IOFixed fixedFromInteger(CFIndex value)
{
    if ((IOFixed)value == kIOFixedNaN)
        return kIOFixedNaN;
    return (IOFixed)((uint32_t)value << 16);
}

// QUIRK: a double written to an integer member saturates at a wide integer, and a narrower member then
// keeps the low bits; NaN is 0. Not documented. Evidence: G-XM02 (the 16-bit keyboard usage).
// Our choice: the wide integer is a CFIndex (64-bit on LP64), and integer reads of double members convert the same way.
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

// QUIRK: a field of another type is read from and written to a child event of that type. Not documented.
// Evidence: G-XM02, one keyboard child of a scroll event. Our choice, not observed: the event's own type
// first, then the children in the order they were appended, each searched with its own children.
// Test: tests/hid-event-setters.m.
// A field of type NULL (IsRelative to IsBuiltIn, bits of the option flags) is the event's own whatever its
// type, as GET_EVENT_VALUE and SET_EVENT_VALUE in IOHIDEventData.h have it; G-XM02 shows fields 0, 2 and 4
// on a scroll event.
// Returns the data to use for the field if it is large enough, else NULL.
// The darling_ prefix keeps these apart from the HIDFramework category, which calls the C functions.
- (IOHIDEventData *)darling_eventDataForField:(IOHIDEventField)field
{
    IOHIDEventData *data = _event.eventData;
    IOHIDEventType type = IOHIDEventFieldEventType(field);
    if (!data)
        return NULL;
    if (type == kIOHIDEventTypeNULL)
        return data;
    if (data->type != type) {
        CFIndex count = _event.children ? CFArrayGetCount(_event.children) : 0;
        for (CFIndex i = 0; i < count; i++) {
            HIDEvent *child = (__bridge HIDEvent *)CFArrayGetValueAtIndex(_event.children, i);
            IOHIDEventData *found = [child darling_eventDataForField:field];
            if (found)
                return found;
        }
        return NULL;
    }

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
        switch (IOHIDEventFieldEventType(field)) {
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
        switch (IOHIDEventFieldEventType(field)) {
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
#define CAST_DOUBLE_TO_FIXED(value) fixedFromDouble(value)
#undef CAST_INTEGER_TO_FIXED
#define CAST_INTEGER_TO_FIXED(value) fixedFromInteger(value)
#undef CAST_DOUBLE_TO_INTEGER
#define CAST_DOUBLE_TO_INTEGER(value) saturatedInteger(value)

- (void)darling_setDoubleValue:(double)value forField:(IOHIDEventField)field
{
    IOHIDEventData *data = [self darling_eventDataForField:field];
    if (data) {
        switch (IOHIDEventFieldEventType(field)) {
            IOHIDEventSetDoubleFieldsMacro(data, field);
        }
    }
}

- (void)darling_setIntegerValue:(CFIndex)value forField:(IOHIDEventField)field
{
    IOHIDEventData *data = [self darling_eventDataForField:field];
    if (data) {
        switch (IOHIDEventFieldEventType(field)) {
            IOHIDEventSetIntegerFieldsMacro(data, field);
        }
    }
}

#pragma pop_macro("CAST_DOUBLE_TO_INTEGER")
#pragma pop_macro("CAST_INTEGER_TO_FIXED")
#pragma pop_macro("CAST_DOUBLE_TO_FIXED")
#pragma pop_macro("typeof")

// Our choice, not observed: an event that already has a parent, and the target itself or one of its
// ancestors, are not appended, so that the events stay a tree. The parent pointer is not retained and only
// dealloc clears it: a child that outlives its removal from the children array by a caller keeps a dangling
// one. It is not appended again, and nothing may be appended to it.
- (void)darling_appendEvent:(HIDEvent *)child
{
    if (!child || child->_event.parent)
        return;
    for (HIDEvent *event = self; event; event = (__bridge HIDEvent *)event->_event.parent) {
        if (event == child)
            return;
    }
    if (!_event.children)
        _event.children = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFArrayAppendValue(_event.children, (__bridge const void *)child);
    child->_event.parent = (__bridge IOHIDEventRef)self;
}

- (CFArrayRef)darling_children
{
    return _event.children;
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
