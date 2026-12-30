// Copyright (C) 2026 Darling Developers
//
// Guest test (Darling, iokitd running; also runs on macOS): the host's USB devices as IOKit services, reached through
// the IOUSBLib plug-in the way libusb's macOS backend reaches them. For each IOUSBHostDevice:
//   - there is also one by the old class name, IOUSBDevice, and it carries locationID, kUSBAddress, idVendor
//     and idProduct;
//   - IOCreatePlugInInterfaceForService(kIOUSBDeviceUserClientTypeID) loads the plug-in, which answers
//     QueryInterface for kIOUSBDeviceInterfaceID942 and the oldest kIOUSBDeviceInterfaceID;
//   - the device interface reports the same vendor, product and location as the properties, and the
//     descriptor of its first configuration (with the right type and a wTotalLength of at least 9);
//   - CreateInterfaceIterator with every field "don't care" finds the published interfaces, each of
//     which loads through kIOUSBInterfaceUserClientTypeID and reports the device's vendor and its own
//     bInterfaceNumber;
//   - CreateDeviceAsyncEventSource returns a run loop source, and asking again returns the same one;
// Opening a device needs write access to its usbfs node, which this test does not assume, so it only
// reads and changes nothing on any device. With no USB device on the host it prints SKIP.
// Prints PASS or the first FAIL; exit status 0 on PASS, 77 on SKIP.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/usb/IOUSBLib.h>
#include <stdio.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static int countMatching(const char* className)
{
	io_iterator_t iterator;
	if (IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching(className), &iterator) != KERN_SUCCESS)
		return -1;
	int count = 0;
	io_service_t service;
	while ((service = IOIteratorNext(iterator)))
	{
		count++;
		IOObjectRelease(service);
	}
	IOObjectRelease(iterator);
	return count;
}

static uint32_t numberProperty(io_service_t service, CFStringRef key, int* found)
{
	CFTypeRef value = IORegistryEntryCreateCFProperty(service, key, NULL, 0);
	SInt64 number = 0;
	*found = value && CFGetTypeID(value) == CFNumberGetTypeID() && CFNumberGetValue(value, kCFNumberSInt64Type, &number);
	if (value)
		CFRelease(value);
	return (uint32_t) number;
}

static void checkInterfaces(IOUSBDeviceInterface942** device, uint16_t vendor)
{
	IOUSBFindInterfaceRequest request = {
		kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare,
		kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare,
	};
	io_iterator_t iterator;
	IOReturn r = (*device)->CreateInterfaceIterator(device, &request, &iterator);
	CHECK(r == kIOReturnSuccess, "CreateInterfaceIterator 0x%x", r);
	if (r != kIOReturnSuccess)
		return;

	io_service_t service;
	while ((service = IOIteratorNext(iterator)))
	{
		int found;
		uint32_t number = numberProperty(service, CFSTR("bInterfaceNumber"), &found);
		CHECK(found, "interface without bInterfaceNumber");

		IOCFPlugInInterface** plugIn = NULL;
		SInt32 score;
		r = IOCreatePlugInInterfaceForService(service, kIOUSBInterfaceUserClientTypeID, kIOCFPlugInInterfaceID,
				&plugIn, &score);
		CHECK(r == kIOReturnSuccess && plugIn, "interface plug-in 0x%x", r);
		if (plugIn)
		{
			IOUSBInterfaceInterface942** interface = NULL;
			HRESULT h = (*plugIn)->QueryInterface(plugIn, CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID942),
					(LPVOID*) &interface);
			CHECK(h == S_OK && interface, "interface QueryInterface");
			if (interface)
			{
				UInt8 n = 0xff;
				UInt16 v = 0;
				(*interface)->GetInterfaceNumber(interface, &n);
				(*interface)->GetDeviceVendor(interface, &v);
				CHECK(n == number, "interface number %u, property %u", n, number);
				CHECK(v == vendor, "interface vendor %04x, device %04x", v, vendor);
				CHECK((*interface)->GetInterfaceAsyncNotificationPort(interface) == NULL, "interface notification port");
				IOUSBFindInterfaceRequest any = {
					kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare,
					kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare,
				};
				IOUSBDescriptorHeader* first = (*interface)->FindNextAltInterface(interface, NULL, &any);
				CHECK(first && any.bInterfaceClass == ((IOUSBInterfaceDescriptor*) first)->bInterfaceClass
						&& any.bAlternateSetting == 0, "FindNextAltInterface leaves the request");
				(*interface)->Release(interface);
			}
			IODestroyPlugInInterface(plugIn);
		}
		IOObjectRelease(service);
	}
	IOObjectRelease(iterator);
}

static void checkDevice(io_service_t service)
{
	int hasLocation, hasAddress, hasVendor, hasProduct;
	uint32_t location = numberProperty(service, CFSTR("locationID"), &hasLocation);
	numberProperty(service, CFSTR("kUSBAddress"), &hasAddress);
	uint32_t vendor = numberProperty(service, CFSTR("idVendor"), &hasVendor);
	uint32_t product = numberProperty(service, CFSTR("idProduct"), &hasProduct);
	CHECK(hasLocation && hasAddress && hasVendor && hasProduct, "device properties missing");

	IOCFPlugInInterface** plugIn = NULL;
	SInt32 score;
	IOReturn r = IOCreatePlugInInterfaceForService(service, kIOUSBDeviceUserClientTypeID, kIOCFPlugInInterfaceID,
			&plugIn, &score);
	if (r != kIOReturnSuccess || !plugIn)
	{
		// A device whose usbfs node this user cannot read cannot be described
		printf("note: no plug-in for %04x:%04x (0x%x)\n", vendor, product, r);
		return;
	}

	IOUSBDeviceInterface942** device = NULL;
	HRESULT h = (*plugIn)->QueryInterface(plugIn, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID942), (LPVOID*) &device);
	CHECK(h == S_OK && device, "QueryInterface 942");
	IOUSBDeviceInterface** oldest = NULL;
	h = (*plugIn)->QueryInterface(plugIn, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID), (LPVOID*) &oldest);
	CHECK(h == S_OK && oldest, "QueryInterface 100");
	if (oldest)
		(*oldest)->Release(oldest);

	if (device)
	{
		UInt16 v = 0, p = 0;
		UInt32 l = 0;
		(*device)->GetDeviceVendor(device, &v);
		(*device)->GetDeviceProduct(device, &p);
		(*device)->GetLocationID(device, &l);
		CHECK(v == vendor && p == product, "ids %04x:%04x, properties %04x:%04x", v, p, vendor, product);
		CHECK(l == location, "location %08x, property %08x", l, location);
		CHECK((*device)->GetDeviceAsyncNotificationPort(device) == NULL, "device notification port");

		IOUSBConfigurationDescriptorPtr configuration = NULL;
		r = (*device)->GetConfigurationDescriptorPtr(device, 0, &configuration);
		CHECK(r == kIOReturnSuccess && configuration, "configuration 0: 0x%x", r);
		if (configuration)
		{
			CHECK(configuration->bDescriptorType == kUSBConfDesc, "configuration type %u", configuration->bDescriptorType);
			CHECK(USBToHostWord(configuration->wTotalLength) >= 9, "wTotalLength %u", USBToHostWord(configuration->wTotalLength));
		}

		CFRunLoopSourceRef source = NULL;
		r = (*device)->CreateDeviceAsyncEventSource(device, &source);
		CHECK(r == kIOReturnSuccess && source, "CreateDeviceAsyncEventSource 0x%x", r);
		CHECK((*device)->GetDeviceAsyncEventSource(device) == source, "GetDeviceAsyncEventSource");
		if (source)
			CFRelease(source);

		checkInterfaces(device, v);
		(*device)->Release(device);
	}
	IODestroyPlugInInterface(plugIn);
}

int main(void)
{
	int count = countMatching("IOUSBHostDevice");
	CHECK(count >= 0, "IOUSBHostDevice matching failed");
	if (count <= 0)
	{
		printf(failures ? "FAIL\n" : "SKIP: no USB devices on this host\n");
		return failures ? 1 : 77;
	}

	CHECK(countMatching("IOUSBDevice") > 0, "no IOUSBDevice");

	io_iterator_t iterator;
	IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching("IOUSBHostDevice"), &iterator);
	io_service_t service;
	while ((service = IOIteratorNext(iterator)))
	{
		checkDevice(service);
		IOObjectRelease(service);
	}
	IOObjectRelease(iterator);

	printf(failures ? "FAIL\n" : "PASS\n");
	return failures != 0;
}
