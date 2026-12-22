//
//  HIDEventBasePrivate.h
//  IOKitUser
//
//  Created by dekom on 9/11/18.
//

#ifndef HIDEventBasePrivate_h
#define HIDEventBasePrivate_h

#import "HIDEventBase.h"

@interface HIDEvent (Private)

- (nullable instancetype)initWithSize:(NSUInteger)size
                                 type:(IOHIDEventType)type
                            timestamp:(uint64_t)timestamp
                              options:(uint32_t)options;
- (double)doubleValueForField:(IOHIDEventField)field;
- (CFIndex)darling_integerValueForField:(IOHIDEventField)field;
- (void)darling_setDoubleValue:(double)value forField:(IOHIDEventField)field;
- (void)darling_setIntegerValue:(CFIndex)value forField:(IOHIDEventField)field;
- (void)darling_appendEvent:(nullable HIDEvent *)child;
- (nullable CFArrayRef)darling_children;
- (IOOptionBits)eventFlags;
- (void)setEventFlags:(IOOptionBits)flags;
- (IOHIDEventType)eventType;
- (uint64_t)eventTimeStamp;
- (IOHIDEventSenderID)eventSenderID;
- (void)setEventSenderID:(IOHIDEventSenderID)senderID;
- (void)setScrollX:(IOHIDFloat)x y:(IOHIDFloat)y z:(IOHIDFloat)z;

@end

#endif /* HIDEventBasePrivate_h */
