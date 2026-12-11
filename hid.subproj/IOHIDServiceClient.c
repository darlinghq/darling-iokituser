// created for Darling

#include <IOKit/hid/IOHIDServiceClient.h>
#include <IOKit/hid/IOHIDServiceClientPrivate.h>
#include <IOKit/hid/IOHIDEvent.h>
#include "stub-log.h"

DARLING_STUB_HEADER;

CFStringRef IOHIDServiceClientCopyDescription(IOHIDServiceClientRef service) {
	DARLING_STUB_LOG;
	return CFSTR("");
};

IOHIDEventRef IOHIDServiceClientCopyEvent(IOHIDServiceClientRef service, int64_t type, int32_t options, int64_t matching) {
	return NULL;
};

Boolean IOHIDServiceClientSetProperty(IOHIDServiceClientRef service, CFStringRef key, CFTypeRef property) {
	DARLING_STUB_LOG;
	return 0;
};

void _IOHIDServiceClientReleasePrivate(IOHIDServiceClientRef service) {
	DARLING_STUB_LOG;
};
