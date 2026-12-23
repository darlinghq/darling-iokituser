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
extern void IOHIDEventSetEventFlags(IOHIDEventRef event, IOOptionBits flags);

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
        { (CFIndex)(1LL << 50), 0, 0 }, { INT32_MIN, nan, INT32_MIN },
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
        { 65536, 0 }, { 0x80000000L, 0 }, { (CFIndex)(1LL << 50), 0 }, { INT32_MIN, 0 },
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

// G-XM02: a child's field through its parent, and the option fields of an event of another type. The pins of
// GetChildren, cycles, second parents and clearing are not from the probe.
static BOOL childAndOptionPins(void)
{
    IOHIDEventRef scroll = IOHIDEventCreateScrollEvent(kCFAllocatorDefault, 1, 1, 2, 3, 0);
    IOHIDEventRef key = IOHIDEventCreate(kCFAllocatorDefault, kIOHIDEventTypeKeyboard, 1, 0);
    IOHIDEventSetIntegerValue(key, kIOHIDEventFieldKeyboardUsage, 4);
    BOOL childless = IOHIDEventGetChildren(scroll) == NULL;
    IOHIDEventAppendEvent(scroll, key, 0);
    BOOL passes = childless && IOHIDEventGetIntegerValue(scroll, kIOHIDEventFieldKeyboardUsage) == 4;
    IOHIDEventSetIntegerValue(scroll, kIOHIDEventFieldKeyboardUsage, 55);
    passes = passes && IOHIDEventGetIntegerValue(scroll, kIOHIDEventFieldKeyboardUsage) == 55 &&
        IOHIDEventGetIntegerValue(key, kIOHIDEventFieldKeyboardUsage) == 55;

    // Our choice: a cycle is not made.
    IOHIDEventAppendEvent(key, scroll, 0);
    passes = passes && CFArrayGetCount(IOHIDEventGetChildren(scroll)) == 1 &&
        IOHIDEventGetIntegerValue(key, kIOHIDEventFieldScrollX) == 0;

    // Our choice: a second parent is refused.
    IOHIDEventRef other = IOHIDEventCreateScrollEvent(kCFAllocatorDefault, 1, 0, 0, 0, 0);
    IOHIDEventAppendEvent(other, key, 0);
    passes = passes && IOHIDEventGetChildren(other) == NULL &&
        IOHIDEventGetIntegerValue(other, kIOHIDEventFieldKeyboardUsage) == 0;
    CFRelease(other);

    const IOHIDEventField fields[] = { kIOHIDEventFieldIsRelative, kIOHIDEventFieldIsPixelUnits,
        kIOHIDEventFieldIsBuiltIn };
    const IOOptionBits flags[] = { 0x1, 0x4, 0x10 };
    for (int i = 0; i < 3; i++) {
        IOHIDEventSetEventFlags(scroll, 0);
        passes = passes && IOHIDEventGetIntegerValue(scroll, fields[i]) == 0;
        IOHIDEventSetIntegerValue(scroll, fields[i], 1);
        passes = passes && IOHIDEventGetIntegerValue(scroll, fields[i]) == 1 &&
            IOHIDEventGetEventFlags(scroll) == flags[i];
        IOHIDEventSetIntegerValue(scroll, fields[i], 0);
        passes = passes && IOHIDEventGetEventFlags(scroll) == 0;
    }
    CFRelease(key);
    CFRelease(scroll);
    return passes;
}

// G-XM01: rows of (buttonMask, oldButtonMask, options).
static BOOL relativePointerPins(void)
{
    const struct { uint32_t mask, old; IOOptionBits options; } rows[] = {
        { 0, 0, 0 }, { 1, 2, 0 }, { 1, 2, 0x10 }, { 4, 0, 0 }, { 0, 4, 0 }, { 0, 0, 0x20000 },
    };
    BOOL passes = YES;
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        IOHIDEventRef event = IOHIDEventCreateRelativePointerEvent(kCFAllocatorDefault, 1234, 1.5, -2.25, 3.125,
            rows[i].mask, rows[i].old, rows[i].options);
        if (!event)
            return NO;
        const BOOL child = rows[i].mask || rows[i].old, down = rows[i].mask != 0;
        // Pointer fields 0 to 3, then button fields 0 to 4.
        const double want[] = { 1.5, -2.25, 3.125, rows[i].mask, rows[i].mask, child, child, down, down };
        const CFIndex read[] = { 1, -2, 3, rows[i].mask, rows[i].mask, child, child, down, down };
        for (uint32_t f = 0; f < 9; f++) {
            IOHIDEventField field = f < 4 ? (kIOHIDEventTypePointer << 16) | f :
                (kIOHIDEventTypeButton << 16) | (f - 4);
            passes = passes && IOHIDEventGetDoubleValue(event, field) == want[f] &&
                IOHIDEventGetIntegerValue(event, field) == read[f];
        }
        passes = passes && IOHIDEventGetType(event) == kIOHIDEventTypePointer &&
            IOHIDEventGetEventFlags(event) == rows[i].options;
        CFRelease(event);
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

        // VendorDefined data is a CFIndex after the struct: it needs that many bytes of payload.
        BOOL payloads = YES;
        const CFIndex lengths[] = { 0, sizeof(CFIndex) - 1, sizeof(CFIndex) };
        for (int i = 0; i < 3; i++) {
            IOHIDEventRef vendor = _IOHIDEventCreate(kCFAllocatorDefault,
                sizeof(__IOHIDVendorDefinedEventData) + lengths[i], kIOHIDEventTypeVendorDefined, 1, 0);
            IOHIDEventSetIntegerValue(vendor, kIOHIDEventFieldVendorDefinedData, 42);
            payloads = payloads && IOHIDEventGetIntegerValue(vendor, kIOHIDEventFieldVendorDefinedData) ==
                (lengths[i] == sizeof(CFIndex) ? 42 : 0);
            CFRelease(vendor);
        }

        BOOL converts = fixedPins(scroll);

        // Not probed, our choice: integer reads of a double member give 0 for NaN. A bool member is true for any nonzero
        // integer, also one whose low 32 bits are zero (only a 64-bit CFIndex has such values).
        IOHIDEventRef light = IOHIDEventCreate(kCFAllocatorDefault, kIOHIDEventTypeAmbientLightSensor, 1, 0);
        IOHIDEventSetDoubleValue(light, kIOHIDEventFieldAmbientLightColorComponent0, NAN);
        converts = converts &&
            IOHIDEventGetIntegerValue(light, kIOHIDEventFieldAmbientLightColorComponent0) == 0;
        IOHIDEventSetIntegerValue(light, kIOHIDEventFieldAmbientLightDisplayBrightnessChanged,
            (CFIndex)(sizeof(CFIndex) == 8 ? 0x100000000LL : 2));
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
        passes = usagePins(keyboard) && childAndOptionPins() &&
            relativePointerPins() && passes;
        [shortEvent release];
        CFRelease(keyboard);
        CFRelease(scroll);

        puts(passes ? "PASS: HID event field setters" : "FAIL: HID event field setters");
        return passes ? 0 : 1;
    }
}
