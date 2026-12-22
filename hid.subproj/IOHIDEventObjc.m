//
//  IOHIDEventObjc.m
//  iohidobjc
//
//  Created by dekom on 7/30/18.
//

#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/hid/IOHIDEvent.h>
#import <IOKit/hid/IOHIDEventData.h>
#import <IOKit/hid/IOHIDEventPrivate.h>
#import "HIDEventBasePrivate.h"

CFTypeID IOHIDEventGetTypeID(void)
{
    return (CFTypeID)[HIDEvent self];
}

double IOHIDEventGetDoubleValue(IOHIDEventRef event, IOHIDEventField field)
{
    return [(__bridge HIDEvent *)event doubleValueForField:field];
}

CFIndex IOHIDEventGetIntegerValue(IOHIDEventRef event, IOHIDEventField field)
{
    return [(__bridge HIDEvent *)event darling_integerValueForField:field];
}

void IOHIDEventSetDoubleValue(IOHIDEventRef event, IOHIDEventField field, double value)
{
    [(__bridge HIDEvent *)event darling_setDoubleValue:value forField:field];
}

void IOHIDEventSetIntegerValue(IOHIDEventRef event, IOHIDEventField field, CFIndex value)
{
    [(__bridge HIDEvent *)event darling_setIntegerValue:value forField:field];
}

// The options are ignored: the repository's callers pass 0.
void IOHIDEventAppendEvent(IOHIDEventRef target_event, IOHIDEventRef event_to_append, IOOptionBits options)
{
    [(__bridge HIDEvent *)target_event darling_appendEvent:(__bridge HIDEvent *)event_to_append];
}

CFArrayRef IOHIDEventGetChildren(IOHIDEventRef event)
{
    // Not retained. NULL without children is our choice.
    return [(__bridge HIDEvent *)event darling_children];
}

IOOptionBits IOHIDEventGetEventFlags(IOHIDEventRef event)
{
    return [(__bridge HIDEvent *)event eventFlags];
}

IOHIDEventPhaseBits IOHIDEventGetPhase(IOHIDEventRef event)
{
    return (IOHIDEventGetEventFlags(event) >> kIOHIDEventEventOptionPhaseShift) &
        kIOHIDEventEventPhaseMask;
}

void IOHIDEventSetEventFlags(IOHIDEventRef event, IOOptionBits flags)
{
    [(__bridge HIDEvent *)event setEventFlags:flags];
}

void IOHIDEventSetPhase(IOHIDEventRef event, IOHIDEventPhaseBits phase)
{
    IOOptionBits flags = IOHIDEventGetEventFlags(event);

    flags &= ~((IOOptionBits)kIOHIDEventEventPhaseMask << kIOHIDEventEventOptionPhaseShift);
    flags |= ((IOOptionBits)phase & kIOHIDEventEventPhaseMask) << kIOHIDEventEventOptionPhaseShift;
    IOHIDEventSetEventFlags(event, flags);
}

// QUIRK: the arguments are the type, the timestamp and the options; the size of the zeroed data follows
// from the type. Not in the public headers. Evidence: guest probe G-XM03 of Apple's IOKit (types 3 and 6).
// Type 64 returns NULL there too (G-XM03); NULL for every type the headers give no size for is our choice.
// Test: tests/hid-event-setters.m.
IOHIDEventRef IOHIDEventCreate(CFAllocatorRef allocator, IOHIDEventType type, uint64_t timeStamp,
    IOOptionBits options)
{
    size_t dataSize = 0;
    IOHIDEventGetSize(type, dataSize);
    if (!dataSize)
        return NULL;
    return _IOHIDEventCreate(allocator, dataSize, type, timeStamp, options);
}

IOHIDEventType IOHIDEventGetType(IOHIDEventRef event)
{
    return [(__bridge HIDEvent *)event eventType];
}

uint64_t IOHIDEventGetTimeStamp(IOHIDEventRef event)
{
    return [(__bridge HIDEvent *)event eventTimeStamp];
}

IOHIDEventSenderID IOHIDEventGetSenderID(IOHIDEventRef event)
{
    return [(__bridge HIDEvent *)event eventSenderID];
}

void _IOHIDEventSetSenderID(IOHIDEventRef event, IOHIDEventSenderID senderID)
{
    [(__bridge HIDEvent *)event setEventSenderID:senderID];
}

IOHIDEventRef IOHIDEventCreateScrollEvent(CFAllocatorRef allocator, uint64_t timestamp,
    IOHIDFloat x, IOHIDFloat y, IOHIDFloat z, IOOptionBits options)
{
    IOHIDEventRef event = _IOHIDEventCreate(allocator, sizeof(__IOHIDScrollEventData),
        kIOHIDEventTypeScroll, timestamp, options);
    [(__bridge HIDEvent *)event setScrollX:x y:y z:z];
    return event;
}

// QUIRK: a button child is added when either mask is non-zero. Its mask is buttonMask, number and click count
// are 1, and pressure and state are 1 while buttonMask is non-zero, else 0. Not documented.
// Evidence: G-XM01, masks (0,0), (1,2), (4,0) and (0,4). That the button fields live in a child is inferred
// from reads of them through the parent. The child's timestamp (the parent's) and options (0)
// are our choice. Test: tests/hid-event-setters.m.
IOHIDEventRef IOHIDEventCreateRelativePointerEvent(CFAllocatorRef allocator, uint64_t timestamp,
    IOHIDFloat x, IOHIDFloat y, IOHIDFloat z, uint32_t buttonMask, uint32_t oldButtonMask, IOOptionBits options)
{
    IOHIDEventRef event = _IOHIDEventCreate(allocator, sizeof(__IOHIDPointerEventData),
        kIOHIDEventTypePointer, timestamp, options);
    if (!event)
        return NULL;
    IOHIDEventSetDoubleValue(event, kIOHIDEventFieldPointerX, x);
    IOHIDEventSetDoubleValue(event, kIOHIDEventFieldPointerY, y);
    IOHIDEventSetDoubleValue(event, kIOHIDEventFieldPointerZ, z);
    IOHIDEventSetIntegerValue(event, kIOHIDEventFieldPointerButtonMask, buttonMask);

    if (buttonMask || oldButtonMask) {
        IOHIDEventRef button = _IOHIDEventCreate(allocator, sizeof(__IOHIDButtonEventData),
            kIOHIDEventTypeButton, timestamp, 0);
        if (!button) {
            CFRelease(event);
            return NULL;
        }
        IOHIDEventSetIntegerValue(button, kIOHIDEventFieldButtonMask, buttonMask);
        IOHIDEventSetIntegerValue(button, kIOHIDEventFieldButtonNumber, 1);
        IOHIDEventSetIntegerValue(button, kIOHIDEventFieldButtonClickCount, 1);
        IOHIDEventSetIntegerValue(button, kIOHIDEventFieldButtonPressure, buttonMask != 0);
        IOHIDEventSetIntegerValue(button, kIOHIDEventFieldButtonState, buttonMask != 0);
        IOHIDEventAppendEvent(event, button, 0);
        CFRelease(button);
    }
    return event;
}

IOHIDEventRef _IOHIDEventCreate(CFAllocatorRef allocator,
                                CFIndex dataSize,
                                IOHIDEventType type,
                                uint64_t timeStamp,
                                IOOptionBits options)
{
    return (__bridge IOHIDEventRef)[[HIDEvent allocWithZone:(struct _NSZone *)allocator] initWithSize:dataSize
                                                                                                 type:type
                                                                                            timestamp:timeStamp
                                                                                              options:options];
}
