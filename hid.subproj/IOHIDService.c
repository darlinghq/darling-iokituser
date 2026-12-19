// created for Darling

#include <IOKit/hid/IOHIDService.h>
#include <IOKit/hid/IOHIDServicePrivate.h>
#include "stub-log.h"

DARLING_STUB_HEADER;

CFStringRef IOHIDServiceCopyDescription(IOHIDServiceRef svc) {
	DARLING_STUB_LOG;
	return CFSTR("");
};

void _IOHIDServiceReleasePrivate(IOHIDServiceRef svc) {
	DARLING_STUB_LOG;
};

// Stub: returns NULL; behaviour not established. The signatures are not published here, so the functions take no declared arguments.

void * _IOHIDServiceCreateVirtual(void) {
	DARLING_STUB_LOG;
	return NULL;
};

// Stub: does nothing; behaviour not established (the signature is not declared).

void _IOHIDServiceDispatchEvent(void) {
	DARLING_STUB_LOG;
};

// Stub: returns 0; behaviour not established (the signature is not declared).

uint64_t _IOHIDServiceGetSenderID(void) {
	DARLING_STUB_LOG;
	return 0;
};
