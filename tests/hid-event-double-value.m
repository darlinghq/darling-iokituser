/*
 * Copyright (C) 2026 Lubos Dolezel
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import <Foundation/Foundation.h>
#import <IOKit/hid/IOHIDEvent.h>
#import <IOKit/hid/IOHIDEventData.h>
#import "../hid.subproj/HIDEventBasePrivate.h"
#include <math.h>
#include <stdio.h>

_Static_assert(__builtin_types_compatible_p(__typeof__(&IOHIDEventGetFloatValue),
    IOHIDFloat (*)(IOHIDEventRef, IOHIDEventField)),
    "IOHIDEventGetFloatValue must use the platform's IOHIDFloat ABI");

int main(void)
{
    @autoreleasepool {
        const IOOptionBits flags = (IOOptionBits)kIOHIDEventPhaseChanged <<
            kIOHIDEventEventOptionPhaseShift;
        const uint64_t timestamp = UINT64_C(0x100000391);
        IOHIDEventRef event = IOHIDEventCreateScrollEvent(kCFAllocatorDefault,
            timestamp, 1.25, -2.5, 0.125, flags);
        IOHIDEventRef invalidAxes = IOHIDEventCreateScrollEvent(kCFAllocatorDefault,
            timestamp, NAN, 32768, -32768, 0);
        HIDEvent *shortEvent = [[HIDEvent alloc] initWithSize:sizeof(IOHIDEventData)
            type:kIOHIDEventTypeScroll timestamp:0 options:0];
        if (!event || !invalidAxes || !shortEvent)
            return 1;

        IOHIDEventRef shortRef = (__bridge IOHIDEventRef)shortEvent;
        BOOL passes = IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollX) == 1.25 &&
            IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollY) == -2.5 &&
            IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollZ) == 0.125 &&
            IOHIDEventGetFloatValue(event, kIOHIDEventFieldScrollY) == -2.5 &&
            IOHIDEventGetDoubleValue(event, kIOHIDEventFieldTranslationX) == 0.0 &&
            IOHIDEventGetDoubleValue(shortRef, kIOHIDEventFieldScrollX) == 0.0 &&
            IOHIDEventGetEventFlags(event) == flags &&
            IOHIDEventGetPhase(event) == kIOHIDEventPhaseChanged &&
            IOHIDEventGetPhase(shortRef) == kIOHIDEventPhaseUndefined &&
            IOHIDEventGetType(event) == kIOHIDEventTypeScroll &&
            IOHIDEventGetTimeStamp(event) == timestamp &&
            IOHIDEventGetSenderID(event) == kIOHIDEventSenderIDUndefined &&
            isnan(IOHIDEventGetDoubleValue(invalidAxes, kIOHIDEventFieldScrollX)) &&
            isnan(IOHIDEventGetDoubleValue(invalidAxes, kIOHIDEventFieldScrollY)) &&
            isnan(IOHIDEventGetDoubleValue(invalidAxes, kIOHIDEventFieldScrollZ));
        [shortEvent release];
        CFRelease(invalidAxes);
        CFRelease(event);

        puts(passes ? "PASS: HID event floating-point fields" : "FAIL: HID event floating-point fields");
        return passes ? 0 : 1;
    }
}
