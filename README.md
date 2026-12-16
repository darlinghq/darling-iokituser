# darling-iokituser

## Upstream URL

https://github.com/apple-oss-distributions/IOKitUser/tree/IOKitUser-100231.120.3

The vendored revision is Apple's `IOKitUser-100231.120.3` (2026-06-05), imported from
`IOKitUser-1845.120.6`. Apple publishes this repository one squashed commit per release, so the
tree is Apple's and the Darling-specific parts live next to it: `CMakeLists.txt`, `darling/`
(the SDK header forwarders and the IOHIDLib plugin), `iokitdarling.defs`/`iokitdarling.c` (the
requests that have no XNU counterpart), the HID event stubs in `hid.subproj/IOHIDEvent.c` and the
`tests/` for them. `darling/notes/UPDATE_SOURCE.md` lists what has to be preserved when the next
revision is imported.

## Updating Source

When updating the source code, make sure to refer to the [`Updating Sources`](https://docs.darlinghq.org/contributing/updating-sources/index.html#updating-sources) section from the Darling Docs website. Additional details (if any) can be found in [`darling/notes/UPDATE_SOURCE.md`](darling/notes/UPDATE_SOURCE.md).