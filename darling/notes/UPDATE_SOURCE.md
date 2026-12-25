# What Darling adds on top of Apple's IOKitUser tree

The vendored tree is Apple's, imported as a whole (`git diff` against the Apple tag shows nothing
but the items below). Keep every one of them when a newer `IOKitUser-*` release is imported; they
are the things Apple's own build does not have.

## Darling-only files and directories

| Path | What it is |
|---|---|
| `CMakeLists.txt` | Darling's build of `IOKit.framework` and of the `IOHIDLib` plugin. Lists the sources explicitly; Apple's `IOKitUser.xcodeproj` is the reference for the source list. |
| `darling/include/IOKit/**` | The framework's SDK headers: symlinks into this repository, into `darling/submodules/IOHIDFamily` (the HID family headers) and into `darling/submodules/xnu` (the I/O Registry types). `generate_sdk_framework()` in the superproject installs this directory. |
| `darling/IOHIDLib/**` | Darling's `IOHIDLib`: the plugin `IOHIDDeviceCreate()` loads, built from `darling/submodules/IOHIDFamily/IOHIDLib`. |
| `darling/submodules/*` | `IOGraphics`, `IOHIDFamily` plus the three symlinks the superproject fills in (`xnu`, `IONetworkingFamily`, `IOStorageFamily`). |
| `iokitdarling.defs`, `iokitdarling.c` | The `mig` interface for the requests that have no XNU counterpart (user-client memory, the fileport-backed mapping); the matching server side is in `darling-iokitd`. |
| `hid.subproj/stub-log.h`, `hid.subproj/IOHIDEvent.c` | `IOHIDEvent.c` is a license header upstream; Darling fills it with stubs for the event accessors that the system server implements on macOS. |
| `hid.subproj/IOHIDConnectionFilter.h`, `hid.subproj/IOHIDManagerPersistentProperties.h`, `hid.subproj/IOHIDTypes.h` | Headers Apple ships empty or not at all, but which its own sources include. Darling carries the declarations. |
| `tests/IOHIDEventSystemClient-*.c`, `tests/hid-event-double-value.m` | Darling's guest tests for the HID client API. |
| `README.md`, `.gitmodules` | This file and the submodule list. |

## Modifications to Apple's files

They are small and marked with `DARLING`/`__ppc__` guards or a `// modified for Darling` comment:

* `IOKitLib.c` — `IOMasterPort()` looks the master port up from the bootstrap server
  (`org.darlinghq.iokitd`) instead of asking the kernel; `host_get_io_master()` keeps its old name
  (Darling's `osfmk/mach/mach_host.defs` has no `host_get_io_main`); Blocks-only code (dispatch
  queue notifications) is compiled out for the ppc slice; NULL-argument guards in the
  notification and mapping APIs; the fileport-backed `IOConnectMapMemory()` implementation.
* `IOCFPlugIn.c`, `graphics.subproj/IODisplayLib.c` — the ppc slice has no `OSKext` /
  `IOPlatformSupport`.
* `kext.subproj/OSKext.c`, `kext.subproj/cross_link.c` — pointer/integer cleanups.
* `hid.subproj/*` — `// created for Darling` headers, the `HIDDEBUGTRACE()` pointer casts, the
  `IOHIDManagerCopyDevices()` quirk (no matching devices gives `NULL`, not an empty set),
  `IOHIDEvent` accessors, and the HID event client work (run-loop delivery, service identity,
  removal callbacks).
* `pwr_mgt.subproj/IOPMAssertions.c` and friends — `(const void *)(uintptr_t)idx` casts for the
  CFDictionary key lookups and `vm_offset_t`/`return` fixups.
* `ps.subproj/IOPowerSourcesPrivate.h` — Apple's `#include <AppleFeatures/AppleFeatures.h>` is
  dropped (the framework does not exist in Darling and nothing uses it).

## Source list

Apple's `IOKit` target (110 sources at `IOKitUser-100231.120.3`) is reproduced in `CMakeLists.txt`
except for three files Apple publishes but cannot build either, because the headers they include
are not in the tarball: `IOCircularDataQueue.c` (`<IOKit/IOCircularDataQueueImplementation.h>`) and
`display_port.subproj/{IODPPort,IODPHDMIController}.c` (`<IOKit/display_port/…>`, `IOAVLibPrivate.h`,
`IOAVLibUtil.h`).