# kb::canopen

**Experimental** ([ADR-0038](../adr/ADR-0038-canopen-device.md)). The CANopen device side of a product HAL: the CiA 402
drive tables (`kb/canopen/cia402.hpp`, header-only, see the part README in `components/lib/canopen/`)
and the **device node**, which runs the CANopenNode stack over a `kb::iface::CanController`. Used only by the HAL.

```cpp
#include "kb/canopen/device_node.hpp"
```

## What the node does

| Piece | What it gives |
| --- | --- |
| `DeviceNode` | Boots, sends the boot-up message and the heartbeat, answers SDO requests, follows NMT commands; works from the HAL's one owner context |
| `OdBinding` | The const description the HAL hands in: identity (0x1000, 0x1018), the default heartbeat period (0x1017), and the object behind the manufacturer entry 0x2000 |
| `OdU32Ref` | A type-erased reference to that object (`Read(uint32_t&)`, `Write(uint32_t)`, both `noexcept`, answering `OdAccess`) |
| `NodeStatus` | NMT state, error register, bus state, frames lost, sends refused, frames waiting, ownership violations, when the next `Step` is due |

The node never allocates after its constructor, never blocks, and has no virtual functions. The stack's own types do
not appear in any public header; only the files in `components/lib/canopen/boundary/` include them.

## How a HAL uses it

```cpp
kb::iface::CanRxRing<64U> ring;                       // the controller's interrupt pushes, the node's Step pops
Manufacturer object;                                  // Read(uint32_t&) and Write(uint32_t), noexcept, OdAccess
const kb::canopen::OdBinding od{
    .identity = {.device_type = 0x00020192U, .vendor_id = kVendor, .product_code = kProduct,
                 .revision = kRevision, .serial = serial},
    .heartbeat_ms = 100U,
    .manufacturer = kb::canopen::OdU32Ref{object}};
kb::canopen::DeviceNode node{{.node_id = 5U, .bit_rate = 500000U}, kb::iface::CanControllerRef{controller}, ring, od};

if (node.Start(clock.Now()) == kb::Status::Ok) {
  for (;;) {                                          // the owner context's loop
    static_cast<void>(node.Step(clock.Now()));
    // sleep until Snapshot().next_wake_us or until the receive ring's doorbell, then repeat
  }
}
```

`Step(now)` takes the frames out of the ring, runs the stack for the microseconds since the last call, and sends what
the controller has room for. A frame the controller has no slot for stays queued in the stack and goes out in a later
`Step`: nothing waits for the bus. A full ring is counted by the controller as `rx_lost` and shows in `NodeStatus`.

| Answer | When |
| --- | --- |
| `Ok` | done |
| `InvalidArgument` | `Start`: node id outside 1 to 127, or a bit rate or filter the controller refuses |
| `AlreadyStarted` | `Start` on a started node |
| `Busy` | `Start`: another node of this image holds the stack; `Step`: called from inside another call |
| `NotReady` | `Step` before `Start` |

## The object dictionary and the 0x2000 binding

The object dictionary is generated code in the stack's own format. Until the generator (K11) exists it is a small
hand-written stand-in (`boundary/generated/OD.c`): 0x1000, 0x1001, 0x1005, 0x1006, 0x1014, 0x1016, 0x1017, 0x1018 and
one manufacturer object at 0x2000 sub 0 (a 32-bit value). A read or write of 0x2000 goes to the bound object. Its answer
becomes the SDO abort the master sees:

| `OdAccess` | SDO abort |
| --- | --- |
| `Ok` | none |
| `NoData` | 0x08000024, no data available |
| `Refused` | 0x08000022, data cannot be stored in this device state |
| `InvalidValue` | 0x06090030, invalid value |

The values of the binding are loaded when the node starts and stay in the dictionary until the node is stopped and
started again with another binding; there is no store or restore of parameters yet.

## Rules and limits

- **One owner context.** Everything that touches the stack runs in the context that calls `Start` and `Step`. The
  stack's lock macros become a debug-build check of that rule: a call from elsewhere is counted in
  `owner_violations`. A release build compiles the check out.
- **Receive filters.** The node's receive filters (NMT, SYNC, its own SDO request, heartbeat, and the PDO ranges
  0x200 to 0x5FF) are the default COB-IDs. A dictionary that moves a COB-ID (0x1200, 0x1400 and 0x1800 objects, 0x1014,
  0x1005) is not supported until the generator (K11) can derive the filters from it.
- **One node per image.** The stack's objects are global statics (no heap), so a second `DeviceNode` that starts while
  another holds them gets `Busy`.
- **Built objects.** NMT slave and heartbeat producer, heartbeat consumer, SDO server (expedited and segmented), EMCY
  producer, SYNC consumer, RPDO and TPDO. Not built: SDO client, NMT master, gateway, TIME, LEDs, LSS, storage.
- **Reset.** "Reset communication" is done inside `Step`; "reset node" sets a flag the HAL reads once with
  `TakeApplicationReset()`.
- **Bus-off.** The node asks the controller for automatic bus-off recovery. A bus-off or a lost master heartbeat
  takes an operational node back to pre-operational (`CO_NMT_ERR_ON_BUSOFF_HB`).

## Open items

- K11: the object dictionary generator and schema; with it, filters derived from the dictionary's COB-IDs, store and
  restore of parameters, and the 0x2000 object replaced by the HAL's generated entries.
- The CiA 402 axis is not yet wired to the node (the tables are separate).

## SOUP and the build

CANopenNode v4.1 is the pinned submodule `third_party/canopennode` ([SOUP list](../assurance/soup.md)). It is built only
when `KB_PARTS` includes `canopen` and the submodule is checked out, from an explicit file list, as the static library
`kb_canopen_stack`, with its own flags; kb-core's two glue files and the tests keep the strict flags. The stack is not
edited, formatted or scanned. After the build, a gate lists the library's undefined symbols and fails on `malloc`,
`calloc`, `realloc`, `free` or the C++ allocation functions.

The device node tests run CANopenNode, so they run in the build container and on the CI runners (the variable
`KOKEB_CI_CONTAINER=1` or `GITHUB_ACTIONS=true` turns them on; `-DKB_RUN_CANOPEN_NODE_TESTS=ON` forces them) and are
only built on a development host. Compile-fail tests prove that a binding without `Write`, a ring without `Pop` and a
copy of the node do not compile.
