//
//  IOHIDEventObjc.m
//  iohidobjc
//
//  Created by dekom on 7/30/18.
//

#import <CoreFoundation/CoreFoundation.h>
#include <CoreFoundation/CFRuntime.h>
#import <IOKit/hid/IOHIDEvent.h>
#import <IOKit/hid/IOHIDEventData.h>
#import <IOKit/hid/IOHIDEventPrivate.h>
#import "HIDEventBasePrivate.h"
#include <pthread.h>

static CFTypeID __kIOHIDEventTypeID = _kCFRuntimeNotATypeID;
static pthread_once_t __eventTypeInit = PTHREAD_ONCE_INIT;

static const CFRuntimeClass __IOHIDEventClass = {
    0,                                          // version
    "IOHIDEvent",                               // className
    NULL,                                       // init
    NULL,                                       // copy
    NULL,                                       // finalize
    NULL,                                       // equal
    NULL,                                       // hash
    NULL,                                       // copyFormattingDesc
    NULL,                                       //copyDebugDesc
    NULL,                                       // reclaim
    NULL                                        // refcount
};

// __IOHIDEventRegister
//------------------------------------------------------------------------------
void __IOHIDEventRegister(void)
{
    __kIOHIDEventTypeID = _CFRuntimeRegisterClass(&__IOHIDEventClass);
}

//------------------------------------------------------------------------------
// IOHIDEventGetTypeID
//------------------------------------------------------------------------------
CFTypeID IOHIDEventGetTypeID(void)
{
    if (__kIOHIDEventTypeID == _kCFRuntimeNotATypeID) {
        pthread_once(&__eventTypeInit, __IOHIDEventRegister);
    }

    return __kIOHIDEventTypeID;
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

// Creates an event with a zeroed data area of the given size, as the private _IOHIDEventCreate does.
IOHIDEventRef IOHIDEventCreate(CFAllocatorRef allocator, CFIndex dataSize, IOHIDEventType type,
    uint64_t timeStamp, IOOptionBits options)
{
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
