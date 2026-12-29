/*
 This file is part of Darling.

 Copyright (C) 2026 Darling Developers

 Darling is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Darling is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/


#include "IOUSBLibConnection.h"
#include "HostUSB.h"

#include <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* --- event sources ------------------------------------------------------ */

typedef struct Completion {
	struct Completion *next;
	IOAsyncCallback1 callback;
	void *refcon;
	IOReturn result;
	uint32_t length;
} Completion;

/*
 * users: the object it was created for and every pending transfer. When the
 * last one lets go, the run loop source is invalidated. The run loop may be
 * in events_perform() at that moment, so the memory has its own count, which
 * the source shares: references is 1 for the users together and 1 for the
 * source, which CoreFoundation keeps while it performs it.
 */
struct USBLibEventSource {
	pthread_mutex_t lock;
	int users;
	int references;
	bool closed;			/* no more callbacks: their object is gone */
	CFRunLoopSourceRef source;
	CFMutableArrayRef runLoops;	/* where the source is scheduled */
	Completion *first, *last;
};

static void events_schedule(void *info, CFRunLoopRef runLoop, CFStringRef mode)
{
	USBLibEventSource *events = info;
	(void) mode;
	pthread_mutex_lock(&events->lock);
	CFArrayAppendValue(events->runLoops, runLoop);
	pthread_mutex_unlock(&events->lock);
}

static void events_cancel(void *info, CFRunLoopRef runLoop, CFStringRef mode)
{
	USBLibEventSource *events = info;
	(void) mode;
	pthread_mutex_lock(&events->lock);
	CFIndex count = CFArrayGetCount(events->runLoops);
	for (CFIndex i = 0; i < count; i++) {
		if (CFArrayGetValueAtIndex(events->runLoops, i) == runLoop) {
			CFArrayRemoveValueAtIndex(events->runLoops, i);
			break;
		}
	}
	pthread_mutex_unlock(&events->lock);
}

static const void *events_info_retain(const void *info)
{
	USBLibEventSource *events = (USBLibEventSource *) info;
	__atomic_add_fetch(&events->references, 1, __ATOMIC_RELAXED);
	return info;
}

static void drop_completions(USBLibEventSource *events)
{
	while (events->first) {
		Completion *next = events->first->next;
		free(events->first);
		events->first = next;
	}
	events->last = NULL;
}

static void events_info_release(const void *info)
{
	USBLibEventSource *events = (USBLibEventSource *) info;
	if (__atomic_sub_fetch(&events->references, 1, __ATOMIC_ACQ_REL) > 0)
		return;
	if (events->runLoops)
		CFRelease(events->runLoops);
	drop_completions(events);
	pthread_mutex_destroy(&events->lock);
	free(events);
}

static void events_perform(void *info)
{
	USBLibEventSource *events = info;
	pthread_mutex_lock(&events->lock);
	/* Only what is there now, so that callbacks that start transfers do not
	 * keep the run loop here. A callback may close the event source. */
	int count = 0;
	for (Completion *c = events->first; c; c = c->next)
		count++;
	while (count-- > 0 && events->first) {
		Completion *completion = events->first;
		events->first = completion->next;
		if (!events->first)
			events->last = NULL;
		pthread_mutex_unlock(&events->lock);
		if (completion->callback)
			completion->callback(completion->refcon, completion->result, (void *) (uintptr_t) completion->length);
		free(completion);
		pthread_mutex_lock(&events->lock);
	}
	pthread_mutex_unlock(&events->lock);
}

USBLibEventSource *USBLibEventSourceCreate(void)
{
	USBLibEventSource *events = calloc(1, sizeof(*events));
	if (!events)
		return NULL;
	pthread_mutex_init(&events->lock, NULL);
	events->users = 1;
	events->references = 1;
	events->runLoops = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);

	CFRunLoopSourceContext context = {
		.version = 0,
		.info = events,
		.retain = events_info_retain,
		.release = events_info_release,
		.schedule = events_schedule,
		.cancel = events_cancel,
		.perform = events_perform,
	};
	events->source = CFRunLoopSourceCreate(NULL, 0, &context);
	if (!events->runLoops || !events->source) {
		if (events->source)
			CFRelease(events->source);
		events_info_release(events);
		return NULL;
	}
	return events;
}

static USBLibEventSource *events_retain(USBLibEventSource *events)
{
	pthread_mutex_lock(&events->lock);
	events->users++;
	pthread_mutex_unlock(&events->lock);
	return events;
}

void USBLibEventSourceRelease(USBLibEventSource *events)
{
	if (!events)
		return;
	pthread_mutex_lock(&events->lock);
	int left = --events->users;
	pthread_mutex_unlock(&events->lock);
	if (left > 0)
		return;

	CFRunLoopSourceInvalidate(events->source);
	CFRelease(events->source);
	events_info_release(events);
}

void USBLibEventSourceClose(USBLibEventSource *events)
{
	if (!events)
		return;
	pthread_mutex_lock(&events->lock);
	events->closed = true;
	drop_completions(events);
	pthread_mutex_unlock(&events->lock);
	CFRunLoopSourceInvalidate(events->source);
	USBLibEventSourceRelease(events);
}

CFRunLoopSourceRef USBLibEventSourceGetRunLoopSource(USBLibEventSource *events)
{
	return events ? events->source : NULL;
}

static void events_post(USBLibEventSource *events, IOAsyncCallback1 callback, void *refcon,
		IOReturn result, uint32_t length)
{
	Completion *completion = calloc(1, sizeof(*completion));
	if (!completion)
		return;
	completion->callback = callback;
	completion->refcon = refcon;
	completion->result = result;
	completion->length = length;

	pthread_mutex_lock(&events->lock);
	if (events->closed) {
		pthread_mutex_unlock(&events->lock);
		free(completion);
		return;
	}
	if (events->last)
		events->last->next = completion;
	else
		events->first = completion;
	events->last = completion;

	CFRunLoopSourceSignal(events->source);
	CFIndex count = CFArrayGetCount(events->runLoops);
	for (CFIndex i = 0; i < count; i++)
		CFRunLoopWakeUp((CFRunLoopRef) CFArrayGetValueAtIndex(events->runLoops, i));
	pthread_mutex_unlock(&events->lock);
}

/* --- connections -------------------------------------------------------- */

typedef struct Waiter {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	bool done;
	IOReturn result;
	uint32_t length;
} Waiter;

typedef struct Pending {
	struct Pending *next;
	HostUSBAsync *async;
	uint8_t endpoint;		/* 0 for control requests */
	uint8_t *setup;			/* control: our copy of setup + data */
	void *data;			/* control: the caller's buffer */
	uint32_t length;		/* once reaped */
	IOReturn result;		/* once reaped */
	bool deviceToHost;
	struct timespec deadline;	/* tv_sec 0: none */
	IOReturn cancelled;		/* why it was discarded; 0 if it was not */
	int implied;			/* control: the interface it is for, or -1 */
	const void *owner;
	struct Waiter *waiter;		/* a synchronous request waits on it */
	USBLibEventSource *events;
	IOAsyncCallback1 callback;
	void *refcon;
} Pending;

struct USBLibConnection {
	struct USBLibConnection *next;
	int busnum, devnum;
	int references;
	int fd;
	pthread_mutex_t lock;
	pthread_cond_t reaped;		/* transfers were taken off pending */
	Pending *pending;
	bool reaping;
	bool stopping;
	bool gone;			/* the device is; nothing may be reaped any more */
	pthread_t reaper;
	int wake[2];
	const void *claims[256];	/* the owner of each claimed interface */
	uint8_t alternates[256];	/* the alternate setting of each claimed interface */
	uint32_t stalled;		/* bit n: OUT endpoint n, bit 16 + n: IN endpoint n */
};

static pthread_mutex_t connections_lock = PTHREAD_MUTEX_INITIALIZER;
static USBLibConnection *connections;

USBLibConnection *USBLibConnectionGet(int busnum, int devnum)
{
	pthread_mutex_lock(&connections_lock);
	USBLibConnection *connection;
	for (connection = connections; connection; connection = connection->next) {
		/* The numbers of a device that is gone can be given to another one */
		if (connection->busnum == busnum && connection->devnum == devnum
				&& !__atomic_load_n(&connection->gone, __ATOMIC_RELAXED)) {
			connection->references++;
			pthread_mutex_unlock(&connections_lock);
			return connection;
		}
	}

	connection = calloc(1, sizeof(*connection));
	if (connection) {
		connection->busnum = busnum;
		connection->devnum = devnum;
		connection->references = 1;
		connection->fd = -1;
		connection->wake[0] = connection->wake[1] = -1;
		pthread_mutex_init(&connection->lock, NULL);
		pthread_cond_init(&connection->reaped, NULL);
		connection->next = connections;
		connections = connection;
	}
	pthread_mutex_unlock(&connections_lock);
	return connection;
}

static void wake_reaper(USBLibConnection *connection)
{
	if (connection->wake[1] >= 0) {
		char byte = 0;
		(void) !write(connection->wake[1], &byte, 1);
	}
}

void USBLibConnectionRelease(USBLibConnection *connection)
{
	if (!connection)
		return;
	pthread_mutex_lock(&connections_lock);
	if (--connection->references > 0) {
		pthread_mutex_unlock(&connections_lock);
		return;
	}
	for (USBLibConnection **p = &connections; *p; p = &(*p)->next) {
		if (*p == connection) {
			*p = connection->next;
			break;
		}
	}
	pthread_mutex_unlock(&connections_lock);

	/* Nobody can start transfers any more; cancel what is left and let the
	 * reaper hand the results out before it stops. */
	pthread_mutex_lock(&connection->lock);
	for (Pending *p = connection->pending; p; p = p->next) {
		if (!p->cancelled)
			p->cancelled = kIOReturnAborted;
		HostUSBDiscard(connection->fd, p->async);
	}
	connection->stopping = true;
	bool reaping = connection->reaping;
	pthread_mutex_unlock(&connection->lock);

	if (reaping) {
		wake_reaper(connection);
		pthread_join(connection->reaper, NULL);
	}
	if (connection->wake[0] >= 0) {
		close(connection->wake[0]);
		close(connection->wake[1]);
	}
	if (connection->fd >= 0)
		close(connection->fd);
	pthread_cond_destroy(&connection->reaped);
	pthread_mutex_destroy(&connection->lock);
	free(connection);
}

IOReturn USBLibErrnoToIOReturn(int error)
{
	switch (error) {
	case 0:
		return kIOReturnSuccess;
	case EPIPE:
		return kIOUSBPipeStalled;
	case ETIMEDOUT:
		return kIOUSBTransactionTimeout;
	case ENODEV:
	case ESHUTDOWN:
		return kIOReturnNoDevice;
	case ENOENT:
	case ECONNRESET:
		return kIOReturnAborted;
	case EOVERFLOW:
		return kIOReturnOverrun;
	case EACCES:
	case EPERM:
		return kIOReturnNotPrivileged;
	case EBUSY:
		return kIOReturnExclusiveAccess;
	case EINVAL:
		return kIOReturnBadArgument;
	case ENOMEM:
		return kIOReturnNoMemory;
	case EIO:
	case EPROTO:
		return kIOReturnIOError;
	default:
		return kIOReturnError;
	}
}

IOReturn USBLibConnectionOpen(USBLibConnection *connection)
{
	pthread_mutex_lock(&connection->lock);
	IOReturn result = kIOReturnSuccess;
	if (connection->fd < 0) {
		HostUSBDevice device;
		memset(&device, 0, sizeof(device));
		device.busnum = connection->busnum;
		device.devnum = connection->devnum;
		int fd = HostUSBOpen(&device);
		if (fd == -ENOENT || fd == -ENXIO)
			result = kIOReturnNoDevice;
		else if (fd < 0)
			result = USBLibErrnoToIOReturn(-fd);
		else
			connection->fd = fd;
	}
	pthread_mutex_unlock(&connection->lock);
	return result;
}

int USBLibConnectionFD(USBLibConnection *connection)
{
	return connection->fd;
}

bool USBLibConnectionGone(USBLibConnection *connection)
{
	return __atomic_load_n(&connection->gone, __ATOMIC_RELAXED);
}

void USBLibConnectionRetire(USBLibConnection *connection)
{
	pthread_mutex_lock(&connection->lock);
	__atomic_store_n(&connection->gone, true, __ATOMIC_RELAXED);
	for (Pending *p = connection->pending; p; p = p->next) {
		if (!p->cancelled) {
			p->cancelled = kIOReturnAborted;
			HostUSBDiscard(connection->fd, p->async);
		}
	}
	for (int n = 0; n < 256; n++) {
		if (connection->claims[n])
			HostUSBReleaseInterface(connection->fd, n);
		connection->claims[n] = NULL;
	}
	pthread_mutex_unlock(&connection->lock);
}

static uint32_t stall_bit(uint8_t endpoint)
{
	return 1u << ((endpoint & 0x0f) + ((endpoint & 0x80) ? 16 : 0));
}

static void note_result(USBLibConnection *connection, uint8_t endpoint, IOReturn result)
{
	if (result == kIOUSBPipeStalled && endpoint != 0)
		__atomic_or_fetch(&connection->stalled, stall_bit(endpoint), __ATOMIC_RELAXED);
}

bool USBLibStalled(USBLibConnection *connection, uint8_t endpoint)
{
	return (__atomic_load_n(&connection->stalled, __ATOMIC_RELAXED) & stall_bit(endpoint)) != 0;
}

void USBLibClearStalled(USBLibConnection *connection, uint8_t endpoint)
{
	__atomic_and_fetch(&connection->stalled, ~stall_bit(endpoint), __ATOMIC_RELAXED);
}

IOReturn USBLibClaim(USBLibConnection *connection, uint8_t interface, const void *owner)
{
	IOReturn result = USBLibConnectionOpen(connection);
	if (result != kIOReturnSuccess)
		return result;
	pthread_mutex_lock(&connection->lock);
	if (USBLibConnectionGone(connection)) {
		result = kIOReturnNoDevice;
	} else if (connection->claims[interface]) {
		result = connection->claims[interface] == owner ? kIOReturnSuccess : kIOReturnExclusiveAccess;
	} else {
		int r = HostUSBClaimInterface(connection->fd, interface);
		if (r == -EBUSY)
			result = kIOReturnExclusiveAccess;
		else if (r < 0)
			result = USBLibErrnoToIOReturn(-r);
		else {
			connection->claims[interface] = owner;
			connection->alternates[interface] = 0;
		}
	}
	pthread_mutex_unlock(&connection->lock);
	return result;
}

void USBLibUnclaim(USBLibConnection *connection, uint8_t interface, const void *owner)
{
	pthread_mutex_lock(&connection->lock);
	if (connection->claims[interface] == owner) {
		HostUSBReleaseInterface(connection->fd, interface);
		connection->claims[interface] = NULL;
	}
	pthread_mutex_unlock(&connection->lock);
}

IOReturn USBLibSetAlternate(USBLibConnection *connection, uint8_t interface, uint8_t alternate)
{
	/* usbfs would claim the interface again by itself */
	if (USBLibConnectionGone(connection))
		return kIOReturnNoDevice;
	pthread_mutex_lock(&connection->lock);
	int r = HostUSBSetInterface(connection->fd, interface, alternate);
	if (r >= 0)
		connection->alternates[interface] = alternate;
	pthread_mutex_unlock(&connection->lock);
	return r < 0 ? USBLibErrnoToIOReturn(-r) : kIOReturnSuccess;
}

IOReturn USBLibReset(USBLibConnection *connection)
{
	if (USBLibConnectionGone(connection))
		return kIOReturnNoDevice;
	IOReturn result = USBLibConnectionOpen(connection);
	if (result != kIOReturnSuccess)
		return result;
	pthread_mutex_lock(&connection->lock);
	/* A reset takes the claimed interfaces away from usbfs. Letting go of them
	 * first keeps kernel drivers from being bound to them meanwhile. */
	for (int n = 0; n < 256; n++) {
		if (connection->claims[n])
			HostUSBReleaseInterface(connection->fd, n);
	}
	int r = HostUSBReset(connection->fd);
	if (r < 0)
		result = USBLibErrnoToIOReturn(-r);
	else
		__atomic_store_n(&connection->stalled, 0, __ATOMIC_RELAXED);
	for (int n = 0; n < 256; n++) {
		if (!connection->claims[n])
			continue;
		/* One that somebody else got meanwhile stays its owner's here: the
		 * transfers fail until usbfs can claim it for one of them */
		r = HostUSBClaimInterface(connection->fd, n);
		if (r >= 0 && connection->alternates[n])
			r = HostUSBSetInterface(connection->fd, n, connection->alternates[n]);
		if (r < 0 && result == kIOReturnSuccess)
			result = USBLibErrnoToIOReturn(-r);
	}
	pthread_mutex_unlock(&connection->lock);
	return result;
}

static IOReturn submit(USBLibConnection *connection, int type, Pending *p, void *buffer, uint32_t length,
		uint32_t timeout);
static Pending *control_pending(const IOUSBDevRequest *request, int interface);

/*
 * Synchronous requests are URBs too, which this waits for: usbfs has
 * blocking calls, but nothing can abort those.
 */
static IOReturn submit_and_wait(USBLibConnection *connection, int type, Pending *p, void *buffer, uint32_t length,
		uint32_t timeout, uint32_t *done)
{
	Waiter waiter = { .done = false };
	pthread_mutex_init(&waiter.lock, NULL);
	pthread_cond_init(&waiter.cond, NULL);
	p->waiter = &waiter;
	IOReturn result = submit(connection, type, p, buffer, length, timeout);
	if (result == kIOReturnSuccess) {
		pthread_mutex_lock(&waiter.lock);
		while (!waiter.done)
			pthread_cond_wait(&waiter.cond, &waiter.lock);
		pthread_mutex_unlock(&waiter.lock);
		result = waiter.result;
		if (result == kIOReturnSuccess && done)
			*done = waiter.length;
	}
	pthread_cond_destroy(&waiter.cond);
	pthread_mutex_destroy(&waiter.lock);
	return result;
}

IOReturn USBLibControl(USBLibConnection *connection, const IOUSBDevRequest *request, int interface, uint32_t timeout,
		const void *owner, uint32_t *done)
{
	Pending *p = control_pending(request, interface);
	if (!p)
		return kIOReturnNoMemory;
	p->owner = owner;
	return submit_and_wait(connection, HostUSBTransferControl, p, p->setup, 8 + (uint32_t) request->wLength,
			timeout, done);
}

IOReturn USBLibTransfer(USBLibConnection *connection, uint8_t endpoint, bool interrupt, void *buffer,
		uint32_t length, uint32_t timeout, const void *owner, uint32_t *done)
{
	Pending *p = calloc(1, sizeof(*p));
	if (!p)
		return kIOReturnNoMemory;
	p->endpoint = endpoint;
	p->implied = -1;
	p->owner = owner;
	return submit_and_wait(connection, interrupt ? HostUSBTransferInterrupt : HostUSBTransferBulk, p, buffer,
			length, timeout, done);
}

/* --- the reaper ---------------------------------------------------------- */

static bool before(const struct timespec *a, const struct timespec *b)
{
	return a->tv_sec < b->tv_sec || (a->tv_sec == b->tv_sec && a->tv_nsec < b->tv_nsec);
}

/* Hands a reaped transfer's result out. Runs without the connection's lock and
 * may outlive the connection, so it uses neither that nor the caller's buffer. */
static void finish(Pending *p)
{
	free(p->setup);
	if (p->waiter) {
		pthread_mutex_lock(&p->waiter->lock);
		p->waiter->result = p->result;
		p->waiter->length = p->length;
		p->waiter->done = true;
		pthread_cond_signal(&p->waiter->cond);
		pthread_mutex_unlock(&p->waiter->lock);
	} else {
		events_post(p->events, p->callback, p->refcon, p->result, p->length);
		USBLibEventSourceRelease(p->events);
	}
	free(p);
}

/*
 * usbfs claims an unclaimed interface by itself for a standard or class
 * request to it, and keeps it until the device node is closed. That would
 * keep other processes out of an interface nobody here has open, so it is
 * given back once no such request is left. With the lock held.
 */
static void release_implied(USBLibConnection *connection, int interface)
{
	if (interface < 0 || connection->claims[interface])
		return;
	for (Pending *p = connection->pending; p; p = p->next) {
		if (p->implied == interface)
			return;
	}
	HostUSBReleaseInterface(connection->fd, interface);
}

/* What there is to do for a transfer that was taken off pending, with the lock
 * held: once it is off the list, its owner may free the buffer. */
static void reaped(USBLibConnection *connection, Pending *p, int status, uint32_t length)
{
	p->async = NULL;
	p->next = NULL;
	p->length = length;
	if (p->cancelled && (status == -ENOENT || status == -ECONNRESET))
		p->result = p->cancelled;
	else
		p->result = USBLibErrnoToIOReturn(-status);
	note_result(connection, p->endpoint, p->result);
	if (p->setup && p->deviceToHost && length > 0)
		memcpy(p->data, p->setup + 8, length);
	release_implied(connection, p->implied);
}

/* Takes the entry for a reaped transfer off the list; with the lock held. */
static Pending *take(USBLibConnection *connection, HostUSBAsync *async)
{
	for (Pending **p = &connection->pending; *p; p = &(*p)->next) {
		if ((*p)->async == async) {
			Pending *found = *p;
			*p = found->next;
			return found;
		}
	}
	return NULL;
}

static void *reaper_main(void *arg)
{
	USBLibConnection *connection = arg;

	for (;;) {
		pthread_mutex_lock(&connection->lock);

		struct timespec now, nearest = { 0, 0 };
		clock_gettime(CLOCK_MONOTONIC, &now);
		for (Pending *p = connection->pending; p; p = p->next) {
			if (!p->deadline.tv_sec || p->cancelled)
				continue;
			if (!before(&now, &p->deadline)) {
				p->cancelled = kIOUSBTransactionTimeout;
				HostUSBDiscard(connection->fd, p->async);
			} else if (!nearest.tv_sec || before(&p->deadline, &nearest)) {
				nearest = p->deadline;
			}
		}

		/* Hand out everything that is complete, in the order it completed. */
		Pending *done = NULL, **tail = &done;
		bool gone = false;
		for (;;) {
			HostUSBAsync *async = HostUSBReap(connection->fd);
			if (!async) {
				gone = (errno == ENODEV);
				break;
			}
			Pending *p = take(connection, async);
			int status = async->status;
			uint32_t length = async->actualLength;
			HostUSBFreeAsync(async);
			if (p) {
				reaped(connection, p, status, length);
				*tail = p;
				tail = &p->next;
			}
		}
		if (gone) {
			/*
			 * The kernel may still have some of them for a moment. It
			 * writes to a transfer and its buffer only when it is reaped,
			 * so they can be freed as long as nothing is reaped again.
			 */
			__atomic_store_n(&connection->gone, true, __ATOMIC_RELAXED);
			while (connection->pending) {
				Pending *p = connection->pending;
				connection->pending = p->next;
				HostUSBFreeAsync(p->async);
				reaped(connection, p, -ENODEV, 0);
				*tail = p;
				tail = &p->next;
			}
		}
		if (done)
			pthread_cond_broadcast(&connection->reaped);
		bool stop = gone || (connection->stopping && !connection->pending);
		/* USBLibConnectionRelease joins the thread once it set stopping;
		 * otherwise nobody waits for it. */
		bool joined = connection->stopping;
		if (stop && !joined)
			connection->reaping = false;
		pthread_mutex_unlock(&connection->lock);

		while (done) {
			Pending *next = done->next;
			finish(done);
			done = next;
		}
		if (stop) {
			if (!joined)
				pthread_detach(pthread_self());
			return NULL;
		}

		int timeout = -1;
		if (nearest.tv_sec) {
			clock_gettime(CLOCK_MONOTONIC, &now);
			long long ms = (long long) (nearest.tv_sec - now.tv_sec) * 1000
					+ (nearest.tv_nsec - now.tv_nsec) / 1000000 + 1;
			timeout = ms < 0 ? 0 : (ms > 60000 ? 60000 : (int) ms);
		}
		struct pollfd fds[2] = {
			{ .fd = connection->fd, .events = POLLOUT },
			{ .fd = connection->wake[0], .events = POLLIN },
		};
		if (poll(fds, 2, timeout) > 0 && (fds[1].revents & POLLIN)) {
			char buffer[16];
			(void) !read(connection->wake[0], buffer, sizeof(buffer));
		}
	}
}

/* Starts the reaper if it is not running; with the lock held. */
static IOReturn start_reaper(USBLibConnection *connection)
{
	if (connection->reaping)
		return kIOReturnSuccess;
	if (connection->wake[0] < 0) {
		if (pipe(connection->wake) < 0)
			return kIOReturnNoResources;
		fcntl(connection->wake[0], F_SETFL, O_NONBLOCK);
		fcntl(connection->wake[1], F_SETFL, O_NONBLOCK);
		fcntl(connection->wake[0], F_SETFD, FD_CLOEXEC);
		fcntl(connection->wake[1], F_SETFD, FD_CLOEXEC);
	}
	if (pthread_create(&connection->reaper, NULL, reaper_main, connection) != 0)
		return kIOReturnNoResources;
	connection->reaping = true;
	return kIOReturnSuccess;
}

static IOReturn submit(USBLibConnection *connection, int type, Pending *p, void *buffer, uint32_t length,
		uint32_t timeout)
{
	if (!p->events && !p->waiter) {
		free(p->setup);
		free(p);
		return kIOUSBNoAsyncPortErr;
	}
	IOReturn result = USBLibConnectionOpen(connection);
	if (result != kIOReturnSuccess) {
		free(p->setup);
		free(p);
		return result;
	}
	if (timeout) {
		clock_gettime(CLOCK_MONOTONIC, &p->deadline);
		p->deadline.tv_sec += timeout / 1000;
		p->deadline.tv_nsec += (long) (timeout % 1000) * 1000000;
		if (p->deadline.tv_nsec >= 1000000000) {
			p->deadline.tv_sec++;
			p->deadline.tv_nsec -= 1000000000;
		}
	}

	pthread_mutex_lock(&connection->lock);
	if (connection->gone)
		result = kIOReturnNoDevice;
	else
		result = connection->stopping ? kIOReturnNotOpen : start_reaper(connection);
	if (result == kIOReturnSuccess) {
		p->async = HostUSBSubmit(connection->fd, type, p->endpoint, buffer, length, p);
		if (!p->async)
			result = USBLibErrnoToIOReturn(errno);
	}
	if (result != kIOReturnSuccess) {
		if (connection->fd >= 0)
			release_implied(connection, p->implied);
		pthread_mutex_unlock(&connection->lock);
		free(p->setup);
		free(p);
		return result;
	}
	if (p->events)
		events_retain(p->events);
	p->next = connection->pending;
	connection->pending = p;
	pthread_mutex_unlock(&connection->lock);
	if (timeout)
		wake_reaper(connection);
	return kIOReturnSuccess;
}

/* As usbfs looks for the interface of an endpoint: in every alternate setting,
 * then for the endpoint of the other direction */
static int interface_of_endpoint(const HostUSBInterface *interfaces, int count, uint8_t endpoint)
{
	for (int pass = 0; pass < 2; pass++, endpoint ^= 0x80) {
		for (int i = 0; i < count; i++) {
			for (int e = 0; e < interfaces[i].bNumEndpoints; e++) {
				if (interfaces[i].endpoints[e].bEndpointAddress == endpoint)
					return interfaces[i].bInterfaceNumber;
			}
		}
	}
	return -1;
}

int USBLibRequestInterface(const HostUSBDevice *host, int configuration, const IOUSBDevRequest *request)
{
	uint8_t recipient = request->bmRequestType & 0x1f;
	if (recipient == 1 /* interface */)
		return request->wIndex & 0xff;
	if (recipient != 2 /* endpoint */ || !(request->wIndex & 0x7f))
		return -1;

	size_t length;
	int count;
	const uint8_t *descriptor = HostUSBConfigurationByValue(host, configuration, &length);
	if (!descriptor)
		return -1;
	HostUSBInterface *interfaces = HostUSBCopyInterfaces(descriptor, length, &count);
	int found = interface_of_endpoint(interfaces, count, request->wIndex & 0xff);
	free(interfaces);
	return found;
}

static Pending *control_pending(const IOUSBDevRequest *request, int interface)
{
	Pending *p = calloc(1, sizeof(*p));
	if (!p)
		return NULL;
	p->setup = malloc(8 + (size_t) request->wLength);
	if (!p->setup) {
		free(p);
		return NULL;
	}
	/* Vendor requests are not checked against the claims */
	p->implied = (request->bmRequestType & 0x60) == 0x40 ? -1 : interface;
	uint8_t *s = p->setup;
	s[0] = request->bmRequestType;
	s[1] = request->bRequest;
	s[2] = request->wValue & 0xff;
	s[3] = request->wValue >> 8;
	s[4] = request->wIndex & 0xff;
	s[5] = request->wIndex >> 8;
	s[6] = request->wLength & 0xff;
	s[7] = request->wLength >> 8;
	p->deviceToHost = (request->bmRequestType & 0x80) != 0;
	if (!p->deviceToHost && request->wLength)
		memcpy(s + 8, request->pData, request->wLength);
	p->data = request->pData;
	return p;
}

IOReturn USBLibControlAsync(USBLibConnection *connection, const IOUSBDevRequest *request, int interface,
		uint32_t timeout, const void *owner, USBLibEventSource *events, IOAsyncCallback1 callback, void *refcon)
{
	if (!events)
		return kIOUSBNoAsyncPortErr;
	Pending *p = control_pending(request, interface);
	if (!p)
		return kIOReturnNoMemory;
	p->owner = owner;
	p->events = events;
	p->callback = callback;
	p->refcon = refcon;
	return submit(connection, HostUSBTransferControl, p, p->setup, 8 + (uint32_t) request->wLength, timeout);
}

IOReturn USBLibTransferAsync(USBLibConnection *connection, uint8_t endpoint, bool interrupt, void *buffer,
		uint32_t length, uint32_t timeout, const void *owner, USBLibEventSource *events, IOAsyncCallback1 callback,
		void *refcon)
{
	Pending *p = calloc(1, sizeof(*p));
	if (!p)
		return kIOReturnNoMemory;
	p->endpoint = endpoint;
	p->implied = -1;
	p->owner = owner;
	p->events = events;
	p->callback = callback;
	p->refcon = refcon;
	return submit(connection, interrupt ? HostUSBTransferInterrupt : HostUSBTransferBulk, p, buffer, length,
			timeout);
}

void USBLibAbort(USBLibConnection *connection, const void *owner, uint8_t endpoint, IOReturn reason)
{
	pthread_mutex_lock(&connection->lock);
	for (Pending *p = connection->pending; p; p = p->next) {
		if (p->endpoint != endpoint || !p->async || p->cancelled)
			continue;
		if (owner && p->owner != owner)
			continue;
		p->cancelled = reason;
		HostUSBDiscard(connection->fd, p->async);
	}
	pthread_mutex_unlock(&connection->lock);
}

void USBLibAbortOwner(USBLibConnection *connection, const void *owner)
{
	pthread_mutex_lock(&connection->lock);
	for (;;) {
		bool left = false;
		for (Pending *p = connection->pending; p; p = p->next) {
			if (p->owner != owner)
				continue;
			left = true;
			if (!p->cancelled) {
				p->cancelled = kIOReturnAborted;
				HostUSBDiscard(connection->fd, p->async);
			}
		}
		if (!left)
			break;
		pthread_cond_wait(&connection->reaped, &connection->lock);
	}
	pthread_mutex_unlock(&connection->lock);
}
