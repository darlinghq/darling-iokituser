/*
 * Copyright (C) 2026 Lubos Dolezel
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import <Foundation/Foundation.h>
#import <IOKit/hid/IOHIDEvent.h>
#import <IOKit/hid/IOHIDEventData.h>
#import "../hid.subproj/HIDEventBasePrivate.h"
#include <stdio.h>

_Static_assert(__builtin_types_compatible_p(__typeof__(&IOHIDEventGetFloatValue),
    IOHIDFloat (*)(IOHIDEventRef, IOHIDEventField)),
    "IOHIDEventGetFloatValue must use the platform's IOHIDFloat ABI");

@interface ScrollEventFixture : HIDEvent
- (void)setTestAxes;
@end

@implementation ScrollEventFixture
- (void)setTestAxes
{
    IOHIDScrollEventData *data = (IOHIDScrollEventData *)_event.eventData;
    data->position.x = CAST_DOUBLE_TO_FIXED(1.25);
    data->position.y = CAST_DOUBLE_TO_FIXED(-2.5);
    data->position.z = CAST_DOUBLE_TO_FIXED(0.125);
}
@end

int main(void)
{
    @autoreleasepool {
        const IOOptionBits flags = (IOOptionBits)kIOHIDEventPhaseChanged <<
            kIOHIDEventEventOptionPhaseShift;
        ScrollEventFixture *scroll = [[ScrollEventFixture alloc]
            initWithSize:sizeof(__IOHIDScrollEventData) type:kIOHIDEventTypeScroll
            timestamp:0 options:flags];
        HIDEvent *shortEvent = [[HIDEvent alloc] initWithSize:sizeof(IOHIDEventData)
            type:kIOHIDEventTypeScroll timestamp:0 options:0];
        if (!scroll || !shortEvent)
            return 1;

        [scroll setTestAxes];
        IOHIDEventRef event = (__bridge IOHIDEventRef)scroll;
        IOHIDEventRef shortRef = (__bridge IOHIDEventRef)shortEvent;
        BOOL passes = IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollX) == 1.25 &&
            IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollY) == -2.5 &&
            IOHIDEventGetDoubleValue(event, kIOHIDEventFieldScrollZ) == 0.125 &&
            IOHIDEventGetFloatValue(event, kIOHIDEventFieldScrollY) == -2.5 &&
            IOHIDEventGetDoubleValue(event, kIOHIDEventFieldTranslationX) == 0.0 &&
            IOHIDEventGetDoubleValue(shortRef, kIOHIDEventFieldScrollX) == 0.0 &&
            IOHIDEventGetEventFlags(event) == flags &&
            IOHIDEventGetPhase(event) == kIOHIDEventPhaseChanged &&
            IOHIDEventGetPhase(shortRef) == kIOHIDEventPhaseUndefined;
        [shortEvent release];
        [scroll release];

        puts(passes ? "PASS: HID event floating-point fields" : "FAIL: HID event floating-point fields");
        return passes ? 0 : 1;
    }
}
