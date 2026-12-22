/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import <Foundation/Foundation.h>
#import <IOKit/hid/IOHIDEvent.h>
#import <IOKit/hid/IOHIDEventData.h>
#import <IOKit/hid/IOHIDEventPrivate.h>
#import "../hid.subproj/HIDEventBasePrivate.h"
#include <math.h>
#include <stdio.h>

// Exported by IOKit, but declared in none of its headers.
extern IOHIDEventRef IOHIDEventCreate(CFAllocatorRef allocator, IOHIDEventType type, uint64_t timeStamp,
    IOOptionBits options);

// G-XM02: what a 16.16 field holds after a double (or float) and after an integer is written to it.
static BOOL fixedPins(IOHIDEventRef scroll)
{
    const double nan = NAN, top = INT32_MAX / 65536.0;
    const struct { double in, out; CFIndex read; } doubles[] = {
        { 1.99, 130416 / 65536.0, 1 }, { -1.99, -130416 / 65536.0, -1 }, { 32767, 32767, 32767 },
        { 32768, top, 32767 }, { 40000, top, 32767 }, { -32768, nan, INT32_MIN }, { -40000, nan, INT32_MIN },
        { 1e300, top, 32767 }, { INFINITY, top, 32767 }, { -INFINITY, nan, INT32_MIN }, { NAN, nan, INT32_MIN },
    };
    const struct { CFIndex in; double out; CFIndex read; } integers[] = {
        { 32767, 32767, 32767 }, { 32768, nan, INT32_MIN }, { 40000, -25536, -25536 },
        { -32768, nan, INT32_MIN }, { -40000, 25536, 25536 }, { 65536, 0, 0 }, { 0x80000000L, nan, INT32_MIN },
        { 1L << 50, 0, 0 }, { INT32_MIN, nan, INT32_MIN },
    };
    const IOHIDEventField field = kIOHIDEventFieldScrollZ;
    BOOL passes = YES;
#define HOLDS(want, integer) ((isnan(want) ? isnan(IOHIDEventGetDoubleValue(scroll, field)) : \
    IOHIDEventGetDoubleValue(scroll, field) == (want)) && IOHIDEventGetIntegerValue(scroll, field) == (integer))
    for (size_t i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i++) {
        IOHIDEventSetDoubleValue(scroll, field, 5);
        IOHIDEventSetDoubleValue(scroll, field, doubles[i].in);
        passes = passes && HOLDS(doubles[i].out, doubles[i].read);
        IOHIDEventSetDoubleValue(scroll, field, 5);
        IOHIDEventSetFloatValue(scroll, field, doubles[i].in);
        passes = passes && HOLDS(doubles[i].out, doubles[i].read);
    }
    for (size_t i = 0; i < sizeof(integers) / sizeof(integers[0]); i++) {
        IOHIDEventSetDoubleValue(scroll, field, 5);
        IOHIDEventSetIntegerValue(scroll, field, integers[i].in);
        passes = passes && HOLDS(integers[i].out, integers[i].read);
    }
#undef HOLDS
    return passes;
}

// G-XM02: the 16-bit keyboard usage keeps the low bits.
static BOOL usagePins(IOHIDEventRef keyboard)
{
    const struct { double in; CFIndex out; } doubles[] = {
        { 1.99, 1 }, { -1.99, 65535 }, { 32767, 32767 }, { 32768, 32768 }, { 40000, 40000 }, { -32768, 32768 },
        { -40000, 25536 }, { 1e300, 65535 }, { INFINITY, 65535 }, { -INFINITY, 0 }, { NAN, 0 },
    };
    const struct { CFIndex in, out; } integers[] = {
        { 32767, 32767 }, { 32768, 32768 }, { 40000, 40000 }, { -32768, 32768 }, { -40000, 25536 },
        { 65536, 0 }, { 0x80000000L, 0 }, { 1L << 50, 0 }, { INT32_MIN, 0 },
    };
    const IOHIDEventField field = kIOHIDEventFieldKeyboardUsage;
    BOOL passes = YES;
    for (size_t i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i++) {
        IOHIDEventSetIntegerValue(keyboard, field, 5);
        IOHIDEventSetDoubleValue(keyboard, field, doubles[i].in);
        passes = passes && IOHIDEventGetIntegerValue(keyboard, field) == doubles[i].out;
    }
    for (size_t i = 0; i < sizeof(integers) / sizeof(integers[0]); i++) {
        IOHIDEventSetIntegerValue(keyboard, field, 5);
        IOHIDEventSetIntegerValue(keyboard, field, integers[i].in);
        passes = passes && IOHIDEventGetIntegerValue(keyboard, field) == integers[i].out;
    }
    return passes;
}

int main(void)
{
    @autoreleasepool {
        IOHIDEventRef scroll = IOHIDEventCreateScrollEvent(kCFAllocatorDefault, 1, 0, 0, 0, 0);
        IOHIDEventRef keyboard = IOHIDEventCreate(kCFAllocatorDefault, kIOHIDEventTypeKeyboard, 1, 0);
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

        // G-XM03: the type and the timestamp of the public creator.
        BOOL created = IOHIDEventGetType(keyboard) == kIOHIDEventTypeKeyboard;
        IOHIDEventRef stamped = IOHIDEventCreate(kCFAllocatorDefault, kIOHIDEventTypeScroll, 0x1122334455ULL, 0);
        created = created && stamped && IOHIDEventGetType(stamped) == kIOHIDEventTypeScroll &&
            IOHIDEventGetTimeStamp(stamped) == 0x1122334455ULL;
        if (stamped)
            CFRelease(stamped);

        // VendorDefined data is a CFIndex after the struct: it needs 8 bytes of payload.
        BOOL payloads = YES;
        const CFIndex lengths[] = { 0, 7, 8 };
        for (int i = 0; i < 3; i++) {
            IOHIDEventRef vendor = _IOHIDEventCreate(kCFAllocatorDefault,
                sizeof(__IOHIDVendorDefinedEventData) + lengths[i], kIOHIDEventTypeVendorDefined, 1, 0);
            IOHIDEventSetIntegerValue(vendor, kIOHIDEventFieldVendorDefinedData, 42);
            payloads = payloads && IOHIDEventGetIntegerValue(vendor, kIOHIDEventFieldVendorDefinedData) ==
                (lengths[i] == 8 ? 42 : 0);
            CFRelease(vendor);
        }

        BOOL converts = fixedPins(scroll);

        // Not probed, our choice: integer reads of a double member give 0 for NaN. A bool member is true for any nonzero
        // integer, also one whose low 32 bits are zero.
        IOHIDEventRef light = IOHIDEventCreate(kCFAllocatorDefault, kIOHIDEventTypeAmbientLightSensor, 1, 0);
        IOHIDEventSetDoubleValue(light, kIOHIDEventFieldAmbientLightColorComponent0, NAN);
        converts = converts &&
            IOHIDEventGetIntegerValue(light, kIOHIDEventFieldAmbientLightColorComponent0) == 0;
        IOHIDEventSetIntegerValue(light, kIOHIDEventFieldAmbientLightDisplayBrightnessChanged, 0x100000000L);
        converts = converts &&
            IOHIDEventGetIntegerValue(light, kIOHIDEventFieldAmbientLightDisplayBrightnessChanged) == 1;
        CFRelease(light);

        // Fields of a type the event does not have (G-XM02), short data and a NULL event (our choice) are ignored.
        IOHIDEventRef shortRef = (__bridge IOHIDEventRef)shortEvent;
        IOHIDEventRef volatile nullEvent = NULL;
        IOHIDEventSetIntegerValue(scroll, kIOHIDEventFieldKeyboardUsage, 99);
        IOHIDEventSetDoubleValue(keyboard, kIOHIDEventFieldScrollX, 99);
        IOHIDEventSetDoubleValue(shortRef, kIOHIDEventFieldScrollX, 1);
        IOHIDEventSetIntegerValue(nullEvent, kIOHIDEventFieldScrollX, 1);
        IOHIDEventSetDoubleValue(nullEvent, kIOHIDEventFieldScrollX, 1);

        BOOL passes = created && payloads && converts &&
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
        passes = usagePins(keyboard) && passes;
        [shortEvent release];
        CFRelease(keyboard);
        CFRelease(scroll);

        puts(passes ? "PASS: HID event field setters" : "FAIL: HID event field setters");
        return passes ? 0 : 1;
    }
}
