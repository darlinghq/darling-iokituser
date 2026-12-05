// Copyright (C) 2026 Lubos Dolezel
//
// Darling guest test (also runs on macOS): IOHIDEventSystemClientCreateSimpleClient(),
// declared in <IOKit/hidsystem/IOHIDEventSystemClient.h>.
//
// Contract (public header): the function returns an IOHIDEventSystemClientRef on success, which
// the caller releases with CFRelease; IOHIDEventSystemClientCopyProperty() returns a property or
// NULL, and IOHIDEventSystemClientCopyServices() an array of service clients or NULL.
// The test looks the function up with dlsym, so a missing export is a FAIL line rather than a
// load-time abort, and checks that
//   - the client is not NULL and its CFTypeID is IOHIDEventSystemClientGetTypeID();
//   - IOHIDEventSystemClientCopyProperty() for a key no event system has returns NULL;
//   - IOHIDEventSystemClientCopyServices() returns NULL or a CFArray;
//   - two clients are distinct objects, and both can be released.
// Prints PASS or the first FAIL lines; exit status 0 on PASS.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hidsystem/IOHIDEventSystemClient.h>
#include <dlfcn.h>
#include <stdio.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

typedef IOHIDEventSystemClientRef (*CreateSimpleClient)(CFAllocatorRef);

int main(void)
{
	void* iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY);
	CHECK(iokit != NULL, "IOKit does not load");
	if (!iokit)
		return 1;

	CreateSimpleClient create = (CreateSimpleClient) dlsym(iokit, "IOHIDEventSystemClientCreateSimpleClient");
	CHECK(create != NULL, "IOHIDEventSystemClientCreateSimpleClient is not exported");
	if (!create)
		return 1;

	IOHIDEventSystemClientRef client = create(kCFAllocatorDefault);
	CHECK(client != NULL, "no client");
	if (!client)
		return 1;
	CHECK(CFGetTypeID(client) == IOHIDEventSystemClientGetTypeID(), "the client is not an IOHIDEventSystemClient");

	CFTypeRef property = IOHIDEventSystemClientCopyProperty(client, CFSTR("DarlingTestNoSuchProperty"));
	CHECK(property == NULL, "a property no event system has is not NULL");
	if (property)
		CFRelease(property);

	CFArrayRef services = IOHIDEventSystemClientCopyServices(client);
	CHECK(services == NULL || CFGetTypeID(services) == CFArrayGetTypeID(), "the services are not an array");
	if (services)
		CFRelease(services);

	IOHIDEventSystemClientRef second = create(NULL);
	CHECK(second != NULL, "no second client");
	CHECK(second != client, "the second client is the first one");
	if (second)
		CFRelease(second);
	CFRelease(client);

	if (failures == 0)
		printf("PASS\n");
	return failures ? 1 : 0;
}
