#!/usr/bin/env python3
"""Host test for the transfer engine of the IOUSBLib plug-in
(src/external/IOKitUser/darling/IOUSBLib/IOUSBLibConnection.c) and the
asynchronous part of iokitd's HostUSB.c it runs on.

Builds both against minimal CoreFoundation and IOKit stand-ins with $CC and
a pretend usbfs: ioctl() and poll() are replaced by a fake that keeps the
submitted URBs and completes them when the test says so. Checks:
  - an asynchronous control request goes out as setup packet + data, and the
    data of an IN request reaches the caller's buffer;
  - completions are delivered through the event source's run loop source,
    with the result and the length, in order, and only after it is signalled;
  - a transfer past its timeout is discarded and completes with
    kIOUSBTransactionTimeout; an aborted one with kIOReturnAborted;
  - URB statuses map to IOReturn values (stall, overflow, protocol error);
  - when the device goes away every pending transfer completes with
    kIOReturnNoDevice;
  - releasing a connection with transfers pending completes them (aborted)
    and stops the reaper thread;
  - without an event source a request fails with kIOUSBNoAsyncPortErr and
    nothing is submitted;
  - an abort reaches only the transfers of the owner it names, and they
    complete with the reason given (kIOUSBTransactionReturned for a stall
    being cleared);
  - a stall is remembered per endpoint until it is cleared;
  - an interface has one owner in the process, and the kernel is asked to
    claim and release it once;
  - a synchronous control request longer than a page goes as a URB, and a
    synchronous transfer can be aborted and times out like any other;
  - once an owner's transfers are aborted, none of them is in flight;
  - a request to an interface nobody has open does not keep it claimed;
  - a reset keeps the claims and their alternate settings and clears stalls;
  - an event source may be closed from a callback it is running, and runs no
    callback after that;
  - two lookups of one device share one connection; another device gets its own;
  - a retired connection aborts its transfers, drops its claims and answers
    kIOReturnNoDevice.

Usage: CC=cc python3 tests/usb-connection.py [source dir]
The optional source dir defaults to this checkout's src/external.
"""
import os, shlex, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
external = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "..")
iokitd = os.path.join(external, "iokitd", "src")
usblib = os.path.join(external, "IOKitUser", "darling", "IOUSBLib")

HEADERS = {}

HEADERS["CoreFoundation/CoreFoundation.h"] = r"""
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef long CFIndex;
typedef const void *CFTypeRef;
typedef const struct __CFString *CFStringRef;
typedef struct __CFRunLoop *CFRunLoopRef;
typedef struct __CFRunLoopSource *CFRunLoopSourceRef;
typedef struct __CFArray *CFMutableArrayRef;
typedef const void *CFAllocatorRef;
typedef struct { int unused; } CFArrayCallBacks;
extern const CFArrayCallBacks kCFTypeArrayCallBacks;
typedef struct {
	CFIndex version;
	void *info;
	const void *(*retain)(const void *info);
	void (*release)(const void *info);
	CFStringRef (*copyDescription)(const void *info);
	bool (*equal)(const void *a, const void *b);
	unsigned long (*hash)(const void *info);
	void (*schedule)(void *info, CFRunLoopRef rl, CFStringRef mode);
	void (*cancel)(void *info, CFRunLoopRef rl, CFStringRef mode);
	void (*perform)(void *info);
} CFRunLoopSourceContext;
CFRunLoopSourceRef CFRunLoopSourceCreate(CFAllocatorRef a, CFIndex order, CFRunLoopSourceContext *context);
void CFRunLoopSourceSignal(CFRunLoopSourceRef source);
void CFRunLoopSourceInvalidate(CFRunLoopSourceRef source);
void CFRunLoopWakeUp(CFRunLoopRef rl);
CFMutableArrayRef CFArrayCreateMutable(CFAllocatorRef a, CFIndex capacity, const CFArrayCallBacks *callbacks);
void CFArrayAppendValue(CFMutableArrayRef array, const void *value);
CFIndex CFArrayGetCount(CFMutableArrayRef array);
const void *CFArrayGetValueAtIndex(CFMutableArrayRef array, CFIndex index);
void CFArrayRemoveValueAtIndex(CFMutableArrayRef array, CFIndex index);
void CFRelease(CFTypeRef object);
"""

HEADERS["IOKit/IOKitLib.h"] = r"""
#pragma once
#include <CoreFoundation/CoreFoundation.h>
typedef int IOReturn;
typedef unsigned int mach_port_t;
typedef mach_port_t io_object_t, io_service_t, io_connect_t;
typedef void (*IOAsyncCallback1)(void *refcon, IOReturn result, void *arg0);
enum {
	kIOReturnSuccess = 0, kIOReturnError = 1, kIOReturnNoMemory, kIOReturnNoResources, kIOReturnBadArgument,
	kIOReturnExclusiveAccess, kIOReturnNotOpen, kIOReturnNotPrivileged, kIOReturnNoDevice, kIOReturnAborted,
	kIOReturnOverrun, kIOReturnIOError, kIOUSBPipeStalled, kIOUSBTransactionTimeout, kIOUSBNoAsyncPortErr,
	kIOUSBTransactionReturned,
};
"""

HEADERS["IOKit/usb/IOUSBLib.h"] = r"""
#pragma once
#include <IOKit/IOKitLib.h>
typedef struct {
	uint8_t bmRequestType, bRequest;
	uint16_t wValue, wIndex, wLength;
	void *pData;
	uint32_t wLenDone;
} IOUSBDevRequest;
"""

TEST = r"""
#include "IOUSBLibConnection.h"
#include "HostUSB.h"
#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* --- CoreFoundation stand-ins: one run loop, run by the test --------------- */

const CFArrayCallBacks kCFTypeArrayCallBacks;
struct object { int references; void (*destroy)(void *); };
struct __CFRunLoopSource { struct object object; CFRunLoopSourceContext context; int signalled; int valid; };
struct __CFArray { struct object object; const void *values[16]; CFIndex count; };
static pthread_mutex_t loop_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t loop_cond = PTHREAD_COND_INITIALIZER;
static int wakeups;

/* As CoreFoundation does, the source keeps its info */
static void destroy_source(void *o)
{
	CFRunLoopSourceRef s = o;
	if (s->context.release)
		s->context.release(s->context.info);
	free(s);
}

CFRunLoopSourceRef CFRunLoopSourceCreate(CFAllocatorRef a, CFIndex order, CFRunLoopSourceContext *context)
{
	(void) a; (void) order;
	CFRunLoopSourceRef s = calloc(1, sizeof(*s));
	s->object.references = 1;
	s->object.destroy = destroy_source;
	s->context = *context;
	if (context->retain)
		context->retain(context->info);
	s->valid = 1;
	return s;
}
void CFRunLoopSourceSignal(CFRunLoopSourceRef s) { __atomic_store_n(&s->signalled, 1, __ATOMIC_SEQ_CST); }
void CFRunLoopSourceInvalidate(CFRunLoopSourceRef s) { s->valid = 0; }
void CFRunLoopWakeUp(CFRunLoopRef rl)
{
	(void) rl;
	pthread_mutex_lock(&loop_lock);
	wakeups++;
	pthread_cond_broadcast(&loop_cond);
	pthread_mutex_unlock(&loop_lock);
}
CFMutableArrayRef CFArrayCreateMutable(CFAllocatorRef a, CFIndex c, const CFArrayCallBacks *cb) 
{
	(void) a; (void) c; (void) cb;
	CFMutableArrayRef array = calloc(1, sizeof(struct __CFArray));
	array->object.references = 1;
	array->object.destroy = free;
	return array;
}
void CFArrayAppendValue(CFMutableArrayRef a, const void *v) { a->values[a->count++] = v; }
CFIndex CFArrayGetCount(CFMutableArrayRef a) { return a->count; }
const void *CFArrayGetValueAtIndex(CFMutableArrayRef a, CFIndex i) { return a->values[i]; }
void CFArrayRemoveValueAtIndex(CFMutableArrayRef a, CFIndex i) { memmove(&a->values[i], &a->values[i + 1], (a->count - i - 1) * sizeof(void *)); a->count--; }
void CFRelease(CFTypeRef o)
{
	struct object *object = (struct object *) o;
	if (__atomic_sub_fetch(&object->references, 1, __ATOMIC_ACQ_REL) == 0)
		object->destroy(object);
}

static struct __CFRunLoop { int unused; } the_loop;

/* Runs the source if it was signalled; waits up to ms for a wakeup first */
static void run_loop(CFRunLoopSourceRef s, int ms)
{
	struct timespec deadline;
	clock_gettime(CLOCK_REALTIME, &deadline);
	deadline.tv_sec += ms / 1000;
	deadline.tv_nsec += (ms % 1000) * 1000000L;
	if (deadline.tv_nsec >= 1000000000L) { deadline.tv_sec++; deadline.tv_nsec -= 1000000000L; }
	pthread_mutex_lock(&loop_lock);
	while (!__atomic_load_n(&s->signalled, __ATOMIC_SEQ_CST))
		if (pthread_cond_timedwait(&loop_cond, &loop_lock, &deadline) != 0)
			break;
	pthread_mutex_unlock(&loop_lock);
	if (__atomic_exchange_n(&s->signalled, 0, __ATOMIC_SEQ_CST) && s->valid) {
		/* A run loop keeps a source while it performs it */
		__atomic_add_fetch(&s->object.references, 1, __ATOMIC_RELAXED);
		s->context.perform(s->context.info);
		CFRelease(s);
	}
}

/* --- the code under test, on a pretend usbfs -------------------------------- */

/* Never a real descriptor, so it cannot clash with the reaper's wake pipe */
#define FAKE_FD 1000
static int fake_fd = FAKE_FD;
static int fake_ioctl(int fd, unsigned long request, ...);
static int fake_poll(struct pollfd *fds, nfds_t n, int timeout);
#define open(...) (fake_fd)
#define ioctl fake_ioctl
#define poll fake_poll
#include "HostUSB.c"
#include "IOUSBLibConnection.c"
#undef poll
#undef ioctl
#undef open

/* --- pretend usbfs ---------------------------------------------------------- */

#define MAX_URBS 32
static pthread_mutex_t dev_lock = PTHREAD_MUTEX_INITIALIZER;
static struct hostusb_urb *submitted[MAX_URBS];	/* in flight */
static struct hostusb_urb *completed[MAX_URBS];	/* reapable, in order */
static int n_submitted, n_completed, gone, submits, discards, claims, releases;
static int resets, set_alternates, claimed[256];	/* what the kernel has claimed for the fd */
static unsigned char last_setup[8];

static void complete_locked(struct hostusb_urb *urb, int status, int length)
{
	for (int i = 0; i < n_submitted; i++)
		if (submitted[i] == urb) {
			memmove(&submitted[i], &submitted[i + 1], (n_submitted - i - 1) * sizeof(void *));
			n_submitted--;
			urb->status = status;
			urb->actual_length = length;
			completed[n_completed++] = urb;
			return;
		}
}

/* Completes the oldest URB in flight; for an IN control request fills its data */
static void complete_next(int status, int length, unsigned char fill)
{
	pthread_mutex_lock(&dev_lock);
	assert(n_submitted > 0);
	struct hostusb_urb *urb = submitted[0];
	if (urb->type == HOSTUSB_URB_TYPE_CONTROL && length > urb->buffer_length - 8)
		length = urb->buffer_length - 8;
	if (urb->type == HOSTUSB_URB_TYPE_CONTROL && (((unsigned char *) urb->buffer)[0] & 0x80))
		memset((unsigned char *) urb->buffer + 8, fill, length);
	complete_locked(urb, status, length);
	pthread_mutex_unlock(&dev_lock);
}

static int fake_ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	va_start(ap, request);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	assert(fd == fake_fd);
	pthread_mutex_lock(&dev_lock);
	int r = 0;
	if (request == HOSTUSB_SUBMITURB) {
		struct hostusb_urb *urb = arg;
		if (gone) { errno = ENODEV; r = -1; }
		else {
			submitted[n_submitted++] = urb;
			submits++;
			if (urb->type == HOSTUSB_URB_TYPE_CONTROL) {
				memcpy(last_setup, urb->buffer, 8);
				/* usbfs claims the interface of a standard or class request by itself */
				if ((last_setup[0] & 0x1f) == 1 && (last_setup[0] & 0x60) != 0x40)
					claimed[last_setup[4]] = 1;
			}
		}
	} else if (request == HOSTUSB_CLAIMINTERFACE) {
		claims++;
		claimed[*(unsigned int *) arg] = 1;
	} else if (request == HOSTUSB_RELEASEINTERFACE) {
		releases++;
		claimed[*(unsigned int *) arg] = 0;
	} else if (request == HOSTUSB_SETINTERFACE) {
		set_alternates++;
	} else if (request == HOSTUSB_RESET) {
		/* The interfaces usbfs has are taken away from it */
		resets++;
		memset(claimed, 0, sizeof(claimed));
	} else if (request == HOSTUSB_DISCARDURB) {
		discards++;
		complete_locked(arg, -2 /* Linux ENOENT */, 0);
	} else if (request == HOSTUSB_REAPURBNDELAY) {
		if (n_completed) {
			*(struct hostusb_urb **) arg = completed[0];
			memmove(&completed[0], &completed[1], (n_completed - 1) * sizeof(void *));
			n_completed--;
		} else {
			errno = gone ? ENODEV : EAGAIN;
			r = -1;
		}
	} else {
		errno = ENOTTY;
		r = -1;
	}
	pthread_mutex_unlock(&dev_lock);
	return r;
}

/* The device fd is "writable" while a URB can be reaped or the device is gone */
static int fake_poll(struct pollfd *fds, nfds_t n, int timeout)
{
	int waited = 0;
	for (;;) {
		int ready = 0;
		pthread_mutex_lock(&dev_lock);
		int reapable = n_completed > 0 || gone;
		pthread_mutex_unlock(&dev_lock);
		for (nfds_t i = 0; i < n; i++) {
			fds[i].revents = 0;
			if (fds[i].fd == fake_fd && reapable)
				fds[i].revents = POLLOUT;
			else if (fds[i].fd != fake_fd) {
				struct pollfd p = { fds[i].fd, fds[i].events, 0 };
				if (poll(&p, 1, 0) > 0)
					fds[i].revents = p.revents;
			}
			if (fds[i].revents)
				ready++;
		}
		if (ready || (timeout >= 0 && waited >= timeout))
			return ready;
		usleep(1000);
		waited++;
	}
}


/* --- the test --------------------------------------------------------------- */

static int failures;
static char owner_a, owner_b;
#define OWNER_A (&owner_a)
#define OWNER_B (&owner_b)
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static IOReturn results[MAX_URBS];
static uint32_t lengths[MAX_URBS];
static int n_results;
static void callback(void *refcon, IOReturn result, void *arg0)
{
	results[n_results] = result;
	lengths[n_results] = (uint32_t) (uintptr_t) arg0;
	n_results++;
	(void) refcon;
}

/* Completes the next URB once one is in flight */
static void *complete_later(void *arg)
{
	for (int i = 0; i < 2000; i++) {
		pthread_mutex_lock(&dev_lock);
		int waiting = n_submitted;
		pthread_mutex_unlock(&dev_lock);
		if (waiting) {
			complete_next(0, 5000, 0x5a);
			break;
		}
		usleep(1000);
	}
	return arg;
}

/* A synchronous read on another thread */
struct reader { USBLibConnection *connection; const void *owner; uint8_t endpoint; uint32_t timeout; IOReturn result; };
static unsigned char read_buffer[64];
static void *read_sync(void *arg)
{
	struct reader *reader = arg;
	reader->result = USBLibTransfer(reader->connection, reader->endpoint, false, read_buffer, sizeof(read_buffer),
			reader->timeout, reader->owner, NULL);
	return NULL;
}

static void wait_submitted(int count)
{
	for (int i = 0; i < 2000; i++) {
		pthread_mutex_lock(&dev_lock);
		int waiting = n_submitted;
		pthread_mutex_unlock(&dev_lock);
		if (waiting >= count)
			return;
		usleep(1000);
	}
	CHECK(0, "nothing was submitted");
}

/* Closes, from its own callback, the event source that is performing it */
static USBLibEventSource *released_in_callback;
static void releasing_callback(void *refcon, IOReturn result, void *arg0)
{
	callback(refcon, result, arg0);
	USBLibEventSourceClose(released_in_callback);
}

static void wait_results(CFRunLoopSourceRef source, int count, int ms)
{
	for (int i = 0; i < ms / 10 && n_results < count; i++)
		run_loop(source, 10);
}

int main(void)
{
	USBLibConnection *c = USBLibConnectionGet(1, 5);
	CHECK(c && USBLibConnectionGet(1, 5) == c, "one connection per device");
	USBLibConnectionRelease(c);
	USBLibConnection *other = USBLibConnectionGet(1, 6);
	CHECK(other && other != c, "another device, another connection");
	USBLibConnectionRelease(other);
	CHECK(USBLibConnectionOpen(c) == kIOReturnSuccess, "open");

	/* No event source: refused, nothing submitted */
	unsigned char data[64];
	IOUSBDevRequest request = { 0xc0, 0x01, 0x1234, 0x0002, 16, data, 0 };
	CHECK(USBLibControlAsync(c, &request, -1, 0, NULL, NULL, callback, NULL) == kIOUSBNoAsyncPortErr, "no event source");
	CHECK(submits == 0, "submitted without an event source");

	USBLibEventSource *events = USBLibEventSourceCreate();
	CFRunLoopSourceRef source = USBLibEventSourceGetRunLoopSource(events);
	source->context.schedule(source->context.info, &the_loop, NULL);

	/* Control IN: setup packet out, data back into the caller's buffer */
	memset(data, 0, sizeof(data));
	CHECK(USBLibControlAsync(c, &request, -1, 0, OWNER_A, events, callback, NULL) == kIOReturnSuccess, "control submit");
	unsigned char setup[8] = { 0xc0, 0x01, 0x34, 0x12, 0x02, 0x00, 16, 0 };
	CHECK(memcmp(last_setup, setup, 8) == 0, "setup packet");
	run_loop(source, 50);
	CHECK(n_results == 0, "completion before the transfer completed");
	complete_next(0, 10, 0xab);
	wait_results(source, 1, 2000);
	CHECK(n_results == 1 && results[0] == kIOReturnSuccess && lengths[0] == 10, "control result %d", n_results);
	CHECK(data[0] == 0xab && data[9] == 0xab && data[10] == 0, "control data");

	/* Bulk transfers complete in order with their statuses */
	n_results = 0;
	USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibTransferAsync(c, 0x02, true, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibTransferAsync(c, 0x02, true, data, 64, 0, OWNER_A, events, callback, NULL);
	complete_next(-32 /* EPIPE */, 0, 0);
	complete_next(-75 /* EOVERFLOW */, 64, 0);
	complete_next(-71 /* EPROTO */, 0, 0);
	complete_next(0, 7, 0);
	wait_results(source, 4, 2000);
	CHECK(n_results == 4, "bulk results %d", n_results);
	CHECK(results[0] == kIOUSBPipeStalled, "stall -> %x", results[0]);
	CHECK(results[1] == kIOReturnOverrun, "overflow -> %x", results[1]);
	CHECK(results[2] == kIOReturnIOError, "protocol error -> %x", results[2]);
	CHECK(results[3] == kIOReturnSuccess && lengths[3] == 7, "ok -> %x %u", results[3], lengths[3]);
	CHECK(wakeups > 0, "run loop never woken");

	/* Timeout: discarded by the reaper, reported as a transaction timeout */
	n_results = 0;
	int before = discards;
	USBLibTransferAsync(c, 0x81, false, data, 64, 50, OWNER_A, events, callback, NULL);
	wait_results(source, 1, 3000);
	CHECK(n_results == 1 && results[0] == kIOUSBTransactionTimeout, "timeout -> %d %x", n_results, results[0]);
	CHECK(discards == before + 1, "timeout did not discard");

	/* Abort: only the endpoint asked for */
	n_results = 0;
	USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibTransferAsync(c, 0x02, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibAbort(c, NULL, 0x81, kIOReturnAborted);
	wait_results(source, 1, 2000);
	CHECK(n_results == 1 && results[0] == kIOReturnAborted, "abort -> %d %x", n_results, results[0]);
	CHECK(n_submitted == 1, "abort hit the other endpoint");

	/* Abort reaches only the owner asked for, with the reason given */
	n_results = 0;
	USBLibAbort(c, NULL, 0x02, kIOReturnAborted);	/* left over from above */
	wait_results(source, 1, 2000);
	n_results = 0;
	USBLibTransferAsync(c, 0x83, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibTransferAsync(c, 0x83, false, data, 64, 0, OWNER_B, events, callback, NULL);
	USBLibAbort(c, OWNER_A, 0x83, kIOUSBTransactionReturned);
	wait_results(source, 1, 2000);
	CHECK(n_results == 1 && results[0] == kIOUSBTransactionReturned, "owner abort -> %d %x", n_results, results[0]);
	CHECK(n_submitted == 1, "abort reached another owner");
	USBLibAbort(c, OWNER_B, 0x83, kIOReturnAborted);
	wait_results(source, 2, 2000);
	CHECK(n_results == 2 && results[1] == kIOReturnAborted, "second owner abort");

	/* A stall is remembered for the endpoint until it is cleared */
	CHECK(USBLibStalled(c, 0x81), "the stall above is not remembered");
	USBLibClearStalled(c, 0x81);
	n_results = 0;
	USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL);
	complete_next(-32 /* EPIPE */, 0, 0);
	wait_results(source, 1, 2000);
	CHECK(USBLibStalled(c, 0x81) && !USBLibStalled(c, 0x01), "stall not remembered");
	USBLibClearStalled(c, 0x81);
	CHECK(!USBLibStalled(c, 0x81), "stall not cleared");

	/* One owner per interface in the process; the kernel is asked once */
	CHECK(USBLibClaim(c, 1, OWNER_A) == kIOReturnSuccess, "claim");
	CHECK(USBLibClaim(c, 1, OWNER_A) == kIOReturnSuccess, "claim again by the owner");
	CHECK(USBLibClaim(c, 1, OWNER_B) == kIOReturnExclusiveAccess, "claim by another owner");
	USBLibUnclaim(c, 1, OWNER_B);
	CHECK(releases == 0, "released by a non-owner");
	USBLibUnclaim(c, 1, OWNER_A);
	CHECK(claims == 1 && releases == 1, "claims %d releases %d", claims, releases);
	CHECK(USBLibClaim(c, 1, OWNER_B) == kIOReturnSuccess, "claim after release");
	USBLibUnclaim(c, 1, OWNER_B);

	/* A synchronous control request longer than a page goes as a URB */
	static unsigned char big[8192];
	IOUSBDevRequest large = { 0xc0, 0x02, 0, 0, sizeof(big), big, 0 };
	uint32_t done = 0;
	pthread_t completer;
	pthread_create(&completer, NULL, complete_later, NULL);
	IOReturn r = USBLibControl(c, &large, -1, 0, OWNER_A, &done);
	pthread_join(completer, NULL);
	CHECK(r == kIOReturnSuccess && done == 5000 && big[0] == 0x5a && big[4999] == 0x5a && big[5000] == 0,
			"large control %x %u", r, done);
	CHECK(last_setup[6] == 0x00 && last_setup[7] == 0x20, "large control length");

	/* A synchronous transfer can be aborted, as the asynchronous ones */
	struct reader reader = { c, OWNER_A, 0x81, 0, 0 };
	pthread_create(&completer, NULL, read_sync, &reader);
	wait_submitted(1);
	USBLibAbort(c, OWNER_A, 0x81, kIOReturnAborted);
	pthread_join(completer, NULL);
	CHECK(reader.result == kIOReturnAborted, "synchronous abort -> %x", reader.result);
	reader.timeout = 50;
	read_sync(&reader);
	CHECK(reader.result == kIOUSBTransactionTimeout, "synchronous timeout -> %x", reader.result);

	/* Once an owner's transfers are aborted nothing of them is in flight */
	n_results = 0;
	reader.timeout = 0;
	pthread_create(&completer, NULL, read_sync, &reader);
	wait_submitted(1);
	USBLibTransferAsync(c, 0x82, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibTransferAsync(c, 0x82, false, data, 64, 0, OWNER_B, events, callback, NULL);
	USBLibAbortOwner(c, OWNER_A);
	pthread_mutex_lock(&dev_lock);
	CHECK(n_submitted == 1 && n_completed == 0, "left in flight %d %d", n_submitted, n_completed);
	pthread_mutex_unlock(&dev_lock);
	pthread_join(completer, NULL);
	wait_results(source, 1, 2000);
	CHECK(n_results == 1 && results[0] == kIOReturnAborted, "abort of an owner");
	USBLibAbortOwner(c, OWNER_B);
	wait_results(source, 2, 2000);
	CHECK(n_results == 2, "abort of the other owner");

	/* A class request to an interface nobody has open does not keep it */
	IOUSBDevRequest class_request = { 0xa1, 0x01, 0, 3, 16, data, 0 };
	pthread_create(&completer, NULL, complete_later, NULL);
	USBLibControl(c, &class_request, 3, 0, OWNER_A, &done);
	pthread_join(completer, NULL);
	CHECK(!claimed[3], "interface claimed by a request is kept");
	USBLibClaim(c, 3, OWNER_B);
	pthread_create(&completer, NULL, complete_later, NULL);
	USBLibControl(c, &class_request, 3, 0, OWNER_A, &done);
	pthread_join(completer, NULL);
	CHECK(claimed[3], "a request released a claimed interface");

	/* Which interface a request is for: an endpoint in any alternate setting,
	 * or else the one of the other direction */
	static uint8_t descriptors[] = {
		18, 1, 0, 2, 0, 0, 0, 64, 0x09, 0x12, 1, 0, 0, 1, 0, 0, 0, 1,
		9, 2, 9 + 9 + 9 + 7, 0, 1, 1, 0, 0x80, 50,
		9, 4, 5, 0, 0, 0xff, 0, 0, 0,
		9, 4, 5, 1, 1, 0xff, 0, 0, 0,
		7, 5, 0x81, 2, 64, 0, 0,
	};
	HostUSBDevice host = { .descriptors = descriptors, .descriptorsLength = sizeof(descriptors) };
	IOUSBDevRequest to = { .bmRequestType = 0x02, .wIndex = 0x81 };
	CHECK(USBLibRequestInterface(&host, 1, &to) == 5, "endpoint of an alternate setting");
	to.wIndex = 0x01;
	CHECK(USBLibRequestInterface(&host, 1, &to) == 5, "endpoint of the other direction");
	to.wIndex = 0x02;
	CHECK(USBLibRequestInterface(&host, 1, &to) == -1, "no such endpoint");
	to.wIndex = 0;
	CHECK(USBLibRequestInterface(&host, 1, &to) == -1, "endpoint 0");
	to = (IOUSBDevRequest) { .bmRequestType = 0x21, .wIndex = 0x0103 };
	CHECK(USBLibRequestInterface(&host, 1, &to) == 3, "interface");

	/* A reset leaves the claims, their settings and no stalls */
	n_results = 0;
	USBLibSetAlternate(c, 3, 1);
	USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL);
	complete_next(-32 /* EPIPE */, 0, 0);
	wait_results(source, 1, 2000);
	CHECK(USBLibStalled(c, 0x81), "stall before the reset");
	set_alternates = 0;
	CHECK(USBLibReset(c) == kIOReturnSuccess && resets == 1, "reset");
	CHECK(claimed[3] && set_alternates == 1, "claim after reset %d %d", claimed[3], set_alternates);
	CHECK(!USBLibStalled(c, 0x81), "stall after the reset");
	USBLibUnclaim(c, 3, OWNER_B);

	/* The last user lets go while the run loop performs the source */
	n_results = 0;
	released_in_callback = USBLibEventSourceCreate();
	CFRunLoopSourceRef short_lived = USBLibEventSourceGetRunLoopSource(released_in_callback);
	short_lived->context.schedule(short_lived->context.info, &the_loop, NULL);
	for (int i = 0; i < 3; i++)
		USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, released_in_callback, releasing_callback, NULL);
	pthread_mutex_lock(&dev_lock);
	while (n_submitted)
		complete_locked(submitted[0], 0, 1);
	pthread_mutex_unlock(&dev_lock);
	USBLibAbortOwner(c, OWNER_A);	/* waits until all are reaped */
	usleep(20000);
	wait_results(short_lived, 1, 2000);
	CHECK(n_results == 1, "callbacks after the event source was closed: %d", n_results - 1);

	/* The device goes away: what is pending completes with no device */
	n_results = 0;
	USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL);
	pthread_mutex_lock(&dev_lock);
	gone = 1;
	pthread_mutex_unlock(&dev_lock);
	wait_results(source, 1, 2000);
	CHECK(n_results == 1 && results[0] == kIOReturnNoDevice, "gone -> %d %x", n_results, results[0]);
	/* The kernel completes the URB only now: it must not be reaped any more */
	pthread_mutex_lock(&dev_lock);
	CHECK(n_submitted == 1, "in flight when the device went away");
	completed[n_completed++] = submitted[0];
	n_submitted = 0;
	pthread_mutex_unlock(&dev_lock);
	CHECK(USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL) == kIOReturnNoDevice,
			"submit to a gone device");
	usleep(20000);
	other = USBLibConnectionGet(1, 5);
	CHECK(other != c, "a new device with the numbers of the gone one");
	USBLibConnectionRelease(other);
	USBLibConnectionRelease(c);

	/* Releasing with transfers pending aborts them and stops the reaper */
	pthread_mutex_lock(&dev_lock);
	gone = 0;
	n_submitted = n_completed = 0;
	pthread_mutex_unlock(&dev_lock);
	c = USBLibConnectionGet(2, 3);
	n_results = 0;
	USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibTransferAsync(c, 0x82, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibConnectionRelease(c);
	wait_results(source, 2, 2000);
	CHECK(n_results == 2 && results[0] == kIOReturnAborted && results[1] == kIOReturnAborted,
			"release -> %d %x %x", n_results, results[0], results[1]);
	CHECK(n_submitted == 0 && n_completed == 0, "URBs left after release");

	/* A retired connection aborts what is pending, gives up its claims and
	 * does nothing more; the same address gets a new one */
	c = USBLibConnectionGet(2, 4);
	CHECK(USBLibClaim(c, 3, OWNER_A) == kIOReturnSuccess, "claim before retiring");
	n_results = 0;
	USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL);
	USBLibConnectionRetire(c);
	wait_results(source, 1, 2000);
	CHECK(n_results == 1 && results[0] == kIOReturnAborted, "retire -> %d %x", n_results, results[0]);
	CHECK(!claimed[3], "claim kept by a retired connection");
	CHECK(USBLibClaim(c, 3, OWNER_A) == kIOReturnNoDevice, "claim on a retired connection");
	CHECK(USBLibSetAlternate(c, 3, 1) == kIOReturnNoDevice, "alternate on a retired connection");
	CHECK(USBLibReset(c) == kIOReturnNoDevice, "reset of a retired connection");
	CHECK(USBLibTransferAsync(c, 0x81, false, data, 64, 0, OWNER_A, events, callback, NULL) == kIOReturnNoDevice,
			"submit on a retired connection");
	other = USBLibConnectionGet(2, 4);
	CHECK(other != c, "a retired connection is looked up again");
	USBLibConnectionRelease(other);
	USBLibConnectionRelease(c);

	USBLibEventSourceRelease(events);
	printf(failures ? "FAIL\n" : "PASS\n");
	return failures != 0;
}
"""

def main():
    cc = shlex.split(os.environ.get("CC", "cc"))
    with tempfile.TemporaryDirectory() as tmp:
        for name, text in HEADERS.items():
            path = os.path.join(tmp, "include", name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            open(path, "w").write(text)
        test = os.path.join(tmp, "usb-connection-test.c")
        open(test, "w").write("#include <stdarg.h>\n#include <stdlib.h>\n" + TEST)
        exe = os.path.join(tmp, "usb-connection-test")
        cmd = cc + ["-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter", "-pthread",
                    "-I", os.path.join(tmp, "include"), "-I", iokitd, "-I", usblib, test, "-o", exe]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            sys.stdout.write(r.stdout + r.stderr)
            sys.exit("build failed")
        if r.stderr.strip():
            sys.stdout.write(r.stderr)
        r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
        sys.stdout.write(r.stdout + r.stderr)
        sys.exit(r.returncode)

main()
