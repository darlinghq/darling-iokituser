/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import <Foundation/Foundation.h>
#import <IOKit/hid/IOHIDEvent.h>
#import <IOKit/hid/IOHIDEventData.h>
#import "../hid.subproj/HIDEventBasePrivate.h"
#include <math.h>
#include <stdio.h>

// Exported by IOKit, but declared in none of its headers.
extern IOHIDEventRef IOHIDEventCreate(CFAllocatorRef allocator, CFIndex dataSize, IOHIDEventType type,
    uint64_t timeStamp, IOOptionBits options);

int main(void)
{
    @autoreleasepool {
        IOHIDEventRef scroll = IOHIDEventCreateScrollEvent(kCFAllocatorDefault, 1, 0, 0, 0, 0);
        IOHIDEventRef keyboard = IOHIDEventCreate(kCFAllocatorDefault,
            sizeof(__IOHIDKeyboardEventData), kIOHIDEventTypeKeyboard, 1, 0);
        HIDEvent *shortEvent = [[HIDEvent alloc] initWithSize:sizeof(IOHIDEventData)
            type:kIOHIDEventTypeScroll timestamp:0 options:0];
        if (!scroll || !keyboard || !shortEvent)
            return 1;

        IOHIDEventSetDoubleValue(scroll, kIOHIDEventFieldScrollX, -2.5);
        IOHIDEventSetIntegerValue(scroll, kIOHIDEventFieldScrollY, 7);
        IOHIDEventSetIntegerValue(keyboard, kIOHIDEventFieldKeyboardUsagePage, 7);
        IOHIDEventSetIntegerValue(keyboard, kIOHIDEventFieldKeyboardUsage, 4);
        IOHIDEventSetIntegerValue(keyboard, kIOHIDEventFieldKeyboardDown, 1);

        IOHIDEventSetIntegerValue(keyboard, kIOHIDEventFieldKeyboardClickSpeed, 3);
        IOHIDEventSetIntegerValue(keyboard, kIOHIDEventFieldKeyboardStickyKeyPhase, 5);

        // VendorDefined data is a CFIndex after the struct: it needs that many bytes of payload.
        BOOL payloads = YES;
        const CFIndex lengths[] = { 0, sizeof(CFIndex) - 1, sizeof(CFIndex) };
        for (int i = 0; i < 3; i++) {
            IOHIDEventRef vendor = IOHIDEventCreate(kCFAllocatorDefault,
                sizeof(__IOHIDVendorDefinedEventData) + lengths[i], kIOHIDEventTypeVendorDefined, 1, 0);
            IOHIDEventSetIntegerValue(vendor, kIOHIDEventFieldVendorDefinedData, 42);
            payloads = payloads && IOHIDEventGetIntegerValue(vendor, kIOHIDEventFieldVendorDefinedData) ==
                (lengths[i] == sizeof(CFIndex) ? 42 : 0);
            CFRelease(vendor);
        }

        // Values a 16.16 field cannot hold saturate (a guess, see XM2-02). NaN and INT32_MIN stay NaN.
        IOHIDEventSetIntegerValue(scroll, kIOHIDEventFieldScrollZ, 40000);
        BOOL saturates = IOHIDEventGetIntegerValue(scroll, kIOHIDEventFieldScrollZ) == 32767;
        IOHIDEventSetFloatValue(scroll, kIOHIDEventFieldScrollZ, -40000);
        saturates = saturates && IOHIDEventGetIntegerValue(scroll, kIOHIDEventFieldScrollZ) == -32767;
        IOHIDEventSetDoubleValue(scroll, kIOHIDEventFieldScrollZ, NAN);
        saturates = saturates && isnan(IOHIDEventGetDoubleValue(scroll, kIOHIDEventFieldScrollZ));
        IOHIDEventSetIntegerValue(scroll, kIOHIDEventFieldScrollZ, 1);
        IOHIDEventSetIntegerValue(scroll, kIOHIDEventFieldScrollZ, INT32_MIN);
        saturates = saturates && isnan(IOHIDEventGetDoubleValue(scroll, kIOHIDEventFieldScrollZ));

        // Integer reads of a double member give 0 for NaN. A bool member is true for any nonzero
        // integer, also one whose low 32 bits are zero (only a 64-bit CFIndex has such values).
        IOHIDEventRef light = IOHIDEventCreate(kCFAllocatorDefault,
            sizeof(__IOHIDAmbientLightSensorEventData), kIOHIDEventTypeAmbientLightSensor, 1, 0);
        IOHIDEventSetDoubleValue(light, kIOHIDEventFieldAmbientLightColorComponent0, NAN);
        saturates = saturates &&
            IOHIDEventGetIntegerValue(light, kIOHIDEventFieldAmbientLightColorComponent0) == 0;
        IOHIDEventSetIntegerValue(light, kIOHIDEventFieldAmbientLightDisplayBrightnessChanged,
            (CFIndex)(sizeof(CFIndex) == 8 ? 0x100000000LL : 2));
        saturates = saturates &&
            IOHIDEventGetIntegerValue(light, kIOHIDEventFieldAmbientLightDisplayBrightnessChanged) == 1;
        CFRelease(light);

        // Fields of another event type, short data and a NULL event are ignored.
        IOHIDEventRef shortRef = (__bridge IOHIDEventRef)shortEvent;
        IOHIDEventRef volatile nullEvent = NULL;
        IOHIDEventSetIntegerValue(scroll, kIOHIDEventFieldKeyboardUsage, 99);
        IOHIDEventSetDoubleValue(keyboard, kIOHIDEventFieldScrollX, 99);
        IOHIDEventSetDoubleValue(shortRef, kIOHIDEventFieldScrollX, 1);
        IOHIDEventSetIntegerValue(nullEvent, kIOHIDEventFieldScrollX, 1);
        IOHIDEventSetDoubleValue(nullEvent, kIOHIDEventFieldScrollX, 1);

        BOOL passes = payloads && saturates &&
            IOHIDEventGetIntegerValue(keyboard, kIOHIDEventFieldKeyboardClickSpeed) == 3 &&
            IOHIDEventGetIntegerValue(keyboard, kIOHIDEventFieldKeyboardStickyKeyPhase) == 5 &&
            IOHIDEventGetDoubleValue(scroll, kIOHIDEventFieldScrollX) == -2.5 &&
            IOHIDEventGetIntegerValue(scroll, kIOHIDEventFieldScrollY) == 7 &&
            IOHIDEventGetDoubleValue(scroll, kIOHIDEventFieldScrollY) == 7.0 &&
            IOHIDEventGetIntegerValue(keyboard, kIOHIDEventFieldKeyboardUsagePage) == 7 &&
            IOHIDEventGetIntegerValue(keyboard, kIOHIDEventFieldKeyboardUsage) == 4 &&
            IOHIDEventGetIntegerValue(keyboard, kIOHIDEventFieldKeyboardDown) == 1 &&
            IOHIDEventGetIntegerValue(scroll, kIOHIDEventFieldKeyboardUsage) == 0 &&
            IOHIDEventGetDoubleValue(shortRef, kIOHIDEventFieldScrollX) == 0.0 &&
            IOHIDEventGetIntegerValue(nullEvent, kIOHIDEventFieldScrollX) == 0;
        [shortEvent release];
        CFRelease(keyboard);
        CFRelease(scroll);

        puts(passes ? "PASS: HID event field setters" : "FAIL: HID event field setters");
        return passes ? 0 : 1;
    }
}
