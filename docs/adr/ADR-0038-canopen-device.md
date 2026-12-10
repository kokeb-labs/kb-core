# ADR-0038: A CANopen device stack: CANopenNode as SOUP, a CiA 402 table, and how a HAL plugs its object dictionary

Status: Proposed. The deferral until Vortex V5 (owner decision, 2026-12-05) was lifted on 2026-12-06:
`kb::canopen` (K8 to K12 of the HAL completion plan) starts now, beside the Nefas work, and the CiA 402 tables (K9) are
in the tree. Decided now: the SOUP home is kb-core, as this record says; the copy of CANopenNode in the BSP is dropped
when `kb::canopen` lands. The number is provisional until the record is merged. Depends on ADR-0037 (owner
contexts, snapshot cells, `Outcome`). The design record is kept outside kb-core.

In the tree: the CiA 402 tables (K9) and the device node over CANopenNode with its boundary (K10); the page
[kb::canopen](../parts/canopen.md) describes them. The generator and the schema (K11) are still to come.

## Context

kb-core has the client side of CANopen: `driver-canopen-client` and its handler binding (NMT master, SDO client,
heartbeat and EMCY consumer, SYNC producer, PDO, CiA 402 helpers; owner-only). It has no device side: no NMT slave,
no SDO server, no object dictionary, no PDO producer, no heartbeat producer, no CiA 402 drive state machine.

A product HAL now needs one: a single-core motor controller board is a CiA 301 device with the CiA 402 drive
profile, commanded by a CANopen master. Its earlier firmware already used CANopenNode v4 as the device stack, with
these results (design study of that firmware):

| Worked | Hurt |
| --- | --- |
| One object-dictionary YAML generating the stack's OD, the EDS, C++ and Python ids and documentation, with a lock file that forces a revision bump | The CiA 402 state machine, fault policy and routing existed only as host-tested header tables, never linked into the firmware |
| CiA 402 transitions and fault policy as pure, host-tested tables | Every safety line of the drive sat behind an I2C expander; communication loss was not tied to the drive enable |
| CAN interrupt -> lock-free ring -> one stack thread; sends never block; one receive owner | Synchronous expedited SDO from a 200 Hz control loop on another board blocked the loop |
| The same node on a host CAN bus tested by a Python CANopen client in CI | Storage writes stalled the core while the drive was enabled |

The owner decided that the device-side stack goes into kb-core by ADR, with CANopenNode recorded as SOUP and the
CiA 402 state table in kb-core. The CiA 301 and CiA 402 specifications are sold or registered-only and were not
obtained; as for `driver-canopen-client`, kb-core works from public sources and is stricter where they may differ.

## Decision

### 1. A new part, `kb::canopen`

`components/lib/canopen/`, namespace `kb::canopen`, used by HALs only. It depends on `kb::utils`, `kb::rtos`,
`kb::interfaces` and `kb::runtime` (ADR-0037); nothing depends on it. Built only when a HAL asks for it
(`KB_PARTS` includes `canopen`).

| Folder | Holds |
| --- | --- |
| `inc/kb/canopen/` | `device_node.hpp`, `cia402.hpp`, `axis_port.hpp`, `od_binding.hpp`, `can_rx_ring.hpp` (public, no SOUP type in a signature) |
| `boundary/` | the CANopenNode driver glue (`co_driver_kb.cpp`, `CO_driver_target.h`) and the stack configuration header: the only files that include CANopenNode headers. Listed in `deviations/boundary-files.yml` |
| `tests/` | host tests of the table and the glue; the host-bus conformance test |

### 2. CANopenNode is SOUP

- A git submodule of the official CANopenNode repository at a release tag of v4 (`third_party/canopennode`), never
  edited, never MISRA-scanned, its call sites confined to `boundary/`; recorded in `docs/assurance/soup.md`, the SBOM
  inputs and the vulnerability scan scope, with its licence notice in `NOTICE` (to be confirmed against the tag at
  pin time). Reviewed at every bump, like ThreadX (ADR-0015).
- Built objects: NMT slave and heartbeat producer, heartbeat consumer (master liveness), SDO server, EMCY producer,
  SYNC consumer, RPDO and TPDO, storage hooks, LSS slave (optional, off by default). Not built: SDO client, NMT
  master, gateway, TIME producer, LEDs (the HAL drives its own indicator).
- Static allocation only: the stack is configured for global objects (no `calloc`), the OD is generated `const`
  storage plus RAM variables; a host test counts `operator new` and `malloc` at zero after start. If the pinned tag
  cannot be configured without heap use, the record is amended before the pin, not worked around.
- The stack's `CO_LOCK_*` macros and memory barrier are defined in our `CO_driver_target.h` (point 4).

### 3. CAN glue over kb contracts

The stack reaches the CAN controller only through `kb::canopen::boundary`, which implements CANopenNode's driver
functions (`CO_CANmodule_init`, `CO_CANrxBufferInit`, `CO_CANtxBufferInit`, `CO_CANsend`, `CO_CANmodule_process`,
...) with C linkage over two kb contracts:

| Contract | Where | Needs |
| --- | --- | --- |
| `kb::iface::CanBus` (exists) | ports | `EnsureReady`, `Send(frame, timeout)` called with a zero timeout (never blocks), `Receive` |
| `kb::iface::CanController` (new, ADR-0006 concept + `*Ref` + host fake) | ports | bit rate, acceptance filters (standard 11-bit ids), bus state (error active, passive, bus off), error counters, transmit space, bus-off recovery policy, an RX sink the interrupt handler writes into |

`kb::canopen::CanRxRing<N>`: a single-producer ring the port's interrupt handler fills and the stack's owner context
drains (ADR-0009 point 7: interrupts never call the stack). Overflow is counted and reported, never silent. The
stack's receive callbacks (`CO_CANrxBufferInit` handlers) therefore run in the owner context, not in the interrupt.

### 4. Threading: one owner context runs the whole stack

`kb::canopen::DeviceNode<Od, Can>` is stepped by exactly one owner context (role `Service` or `Realtime`, named by
the HAL's context table). Each `Service(now)`: drain the RX ring into the stack, run `CO_process` with the elapsed
microseconds, run SYNC, RPDO and TPDO processing, read the next wake time (`timerNext_us`), publish the node's
snapshot (NMT state, heartbeat-consumer state of the master, SYNC counter, error register, EMCY count, RX overflow,
bus state). The context wakes on an RX doorbell or at the stack's next timer, whichever comes first.

Because every stack call happens in that one context, `CO_LOCK_CAN_SEND`, `CO_LOCK_EMCY` and `CO_LOCK_OD` are
defined as a debug-build owner-context assertion, not as locks. Splitting PDO processing into a second, real-time
context (CANopenNode supports it with real locks) is not allowed by this record; it needs an amendment with measured
timing, and its locks would then map to `kb::rtos::CriticalSection` held for a bounded copy only.

Nothing else touches stack objects. Other contexts see the node only through its snapshot and through the OD
binding (point 5).

### 5. How a HAL plugs its object dictionary

- **Source.** The product's object dictionary is a YAML file owned by the product (HAL or application repository,
  as the product decides), never by kb-core. kb-core owns the YAML schema (`catalog/schemas/canopen-od.schema.json`)
  and the generator.
- **Generator.** `kb canopen od gen <od.yml> -o DIR` writes the stack's `OD.c`/`OD.h`, the EDS, a C++ header of
  index and sub-index constants, a Python constants module for host tools and a documentation page; `kb canopen od
  check` validates the YAML and compares a lock file (`od.lock`: hash of the dictionary content, revision number)
  so a change of content without a revision bump fails. A HAL may contribute a fragment (its hardware objects) that
  the generator merges with the product's file; two definitions of one index are an error.
- **Binding.** `kb::canopen::OdBinding` attaches OD extension callbacks (read and write handlers per object) that
  never call a manager:
  - a read copies from a `kb::runtime::SnapshotReader` (the manager's observation), with the reading's quality
    mapped to the object's error behaviour (a `Failed` or `NotFitted` reading gives an SDO abort "no data
    available", never a stale number);
  - a write posts to a `RequestRing` (exactly-once configuration: SDO download of a parameter) or stores into a
    latest-wins `SnapshotCell` (setpoints from RPDOs), and answers from the `Outcome`: `Refused` becomes the matching
    SDO abort, `Forwarded`/`Accepted` completes the SDO only when the HAL declares the object "write-confirm-later"
    (segmented or deferred response) or answers at once for latest-wins objects.
- **Storage.** Store and restore (0x1010, 0x1011) go through a `BlobStore` contract (a port service), refused with
  an SDO abort while the drive is in Operation Enabled, because a flash write stalls the core.

### 6. CiA 402: a table in kb-core, hardware hooks in the HAL

`kb/canopen/cia402.hpp` is pure `constexpr` data and functions with no stack type:

| Piece | Content |
| --- | --- |
| States | NotReadyToSwitchOn, SwitchOnDisabled, ReadyToSwitchOn, SwitchedOn, OperationEnabled, QuickStopActive, FaultReactionActive, Fault |
| Commands | controlword decoding by mask (Shutdown, SwitchOn, DisableVoltage, QuickStop, DisableOperation, EnableOperation, FaultReset on the rising edge of bit 7) |
| Transitions | the table of transitions 0 to 16: from-state, command or internal event, to-state, and the hardware action required (`None`, `Configure`, `Enable`, `Disable`, `QuickStop`, `Stop(kind)`, `FaultReaction`) |
| Statusword | encoding from the **applied** state reported by the hardware, with the voltage-enabled, warning, remote, target-reached and internal-limit bits from the observation |
| Option codes | 0x605A quick stop, 0x605B shutdown, 0x605C disable operation, 0x605D halt, 0x605E fault reaction, 0x6007 abort connection: value -> `StopKind` (Coast, ShortBrake, Ramp, RampThenCoast) as data |
| Modes | 0x6060/0x6061 values and the supported-modes bitmap 0x6502 as data |

`kb::canopen::Cia402Axis<AxisPort>` runs the table in the stack's owner context: it decodes the controlword, picks
the transition, asks the HAL's axis for the hardware action, and moves the reported state only when the hardware
reports the action applied (`Accepted` outcomes are followed until the observation shows them). It never asserts an
enable on its own.

```cpp
namespace kb::canopen {
enum class StopKind : uint8_t { Coast, ShortBrake, Ramp, RampThenCoast };

/// What the HAL's axis manager offers (implemented by the HAL; the manager lives in its own owner context, so
/// every call returns an Outcome and the result is read from the observation).
template <typename A>
concept AxisPort = requires(A& a, const A& ca, StopKind k, uint32_t epoch, int32_t target, uint8_t mode) {
  { a.Configure() } noexcept -> std::same_as<kb::Outcome>;            // T3: validate and push the parameter image
  { a.Enable(epoch) } noexcept -> std::same_as<kb::Outcome>;          // T4: commutation on + enable, needs authority
  { a.Disable() } noexcept -> std::same_as<kb::Outcome>;
  { a.Stop(k) } noexcept -> std::same_as<kb::Outcome>;
  { a.SetMode(mode) } noexcept -> std::same_as<kb::Outcome>;
  { a.SetTarget(target) } noexcept -> std::same_as<kb::Outcome>;      // latest-wins
  { ca.Observe() } noexcept -> std::same_as<kb::Reading<AxisObservation>>;  // applied state, faults, seq
};

/// Liveness of the master that T4 and OperationEnabled require (heartbeat consumer, RPDO timer or SYNC monitor),
/// from the node's snapshot.
template <typename M>
concept MasterLiveness = requires(const M& m, kb::Instant now) {
  { m.Alive(now) } noexcept -> std::same_as<bool>;
};
}  // namespace kb::canopen
```

`AxisObservation` is defined by kb-core with the fields the table needs (applied state class, enabled, fault
classes, target reached, internal limit, actual position, velocity and torque, `applied_seq`, `stop_round`); a HAL
may carry more in its own observation.

Communication loss (master heartbeat timeout, RPDO timeout) is an internal event of the table and runs the 0x6007
reaction. The table is not the safety layer (ADR-0011): a HAL's safe stop (`SafeLine`, ADR-0037) acts on the drive
independently, and the axis reports the result back into the statusword as Fault or QuickStopActive.

The client side shares the masks: `driver-canopen-client`'s CiA 402 helpers and this table are checked against one
set of constants in a kb-core test (the driver keeps its own copy; the test fails if they differ).

### 7. Ports

| Port | CAN peripheral | Needs for this record |
| --- | --- | --- |
| `port-stm32` | FDCAN in classic CAN mode | standard-id filter elements, RX FIFO 0 new-message interrupt writing the RX ring, TX FIFO with free-level check (non-blocking send), bus-off with automatic or managed recovery (policy from the tree), protocol status and error counters, interrupt priority within the RTOS limit (ADR-0036 point 3, tier named in the tree), message RAM layout in the tree, the vector owned by the port (`kb,irq-owner = "port"`) |
| `port-esp32` | TWAI (driver v2 API) | interrupt handler in IRAM, RX queue sized from the tree, alerts for bus state and errors, single or dual acceptance filter, bus-off recovery, non-blocking transmit, the interrupt installed from the owner context so it lands on that core |
| host port | SocketCAN on Linux, a pipe bus elsewhere | the conformance test of point 8 |

The bit rate, node id default, filter set and bus-off policy are tree properties of the CAN node and the CANopen
node (`kb,canopen-node-id`, `kb,bitrate`); a stored node id (LSS or storage) overrides the default at start.

### 8. Tests

- The CiA 402 table: every transition and every controlword pattern from public sources (the masks and commands
  cross-checked against the public Python CANopen client's profile module, as `driver-canopen-client` did), option
  codes, fault-reset edge, communication loss; mutation-tested like a handler.
- The glue: frames in and out against a fake `CanController`, RX overflow, bus-off, zero-timeout sends.
- Conformance on the host: the real stack on a host CAN bus, driven by a Python CANopen client in CI (NMT, SDO
  expedited and segmented, heartbeat, EMCY, PDO mapping, store/restore, the CiA 402 ladder against a simulated axis
  that delays and refuses actions). This is the earlier firmware's working practice, kept.
- Each HAL adds fault scenarios: master silent in OperationEnabled, axis action never confirmed, SDO write while a
  safe stop is open.

### 9. MISRA C++:2023 and the profile

| Item | Treatment |
| --- | --- |
| CANopenNode sources | SOUP: not scanned, not edited, built with their own flags in a separate static library; warnings from them do not fail kb-core's build, warnings in our boundary files do |
| `extern "C"` driver functions in `boundary/` | a deviation record (`DEV-KBC-0NN`): the stack's driver interface is C; the functions are thin and convert to and from kb types in one place |
| C-style structures from the stack | confined to `boundary/`; no stack type in a public header |
| Generated `OD.c` | generated code, recorded as such; excluded from the scan like the DMA tables, with its generator under test |
| Heap | none (point 2), checked by a host test |

## Consequences

- A product HAL gets a CANopen device with a CiA 402 axis by writing an object-dictionary YAML, an `AxisPort` over
  its axis manager and a context-table row; the stack, the table and the generator are tested once.
- The drive's enable is never asserted by protocol code: the table asks, the axis manager decides with its
  authority and presence, and the statusword shows only applied state.
- kb-core gains a SOUP item to watch, a C boundary, a generator, a schema and a host CAN conformance job.
- Ports gain `CanController`; FDCAN and TWAI support moves forward together with the device stack.
- The client binding and the device table stay separate code with one shared test of their constants.

## Alternatives considered

| Option | Why not |
| --- | --- |
| Keep CANopenNode inside the one HAL that needs it | The owner's decision: the device stack and the CiA 402 table go to kb-core; a second device board would copy it |
| Write our own device stack | The specifications were not obtained; CANopenNode is mature, permissively licensed and was already proven on this board family |
| A commercial stack | Not a pinned, buildable SOUP in public CI; licence cost per product |
| Another open C++ stack | Larger, and its default configuration allocates; no history on these boards |
| Run the stack's receive processing in the interrupt | Puts stack callbacks and OD access in interrupt context; breaks ADR-0009 point 7 and the one-owner rule |
| CiA 402 state machine in each application | It was written that way before and never linked; one table tested once is the owner's choice |
| Direct manager calls from OD callbacks | A second writer on the axis manager, and a blocking bus call inside the stack's context |
