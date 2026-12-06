# ADR-0042: Two port contracts: `CanController` for protocol stacks, `BlobStore` for records that survive a reset

Status: Accepted (2026-12-05; owner decisions 2 and 4 of the HAL completion plan: lift the deferral of the CANopen
work, add a `BlobStore` contract by a short record). The number is provisional until the record is merged. Gives
ADR-0038 point 3 its `CanController` and point 5 its `BlobStore`; ADR-0038 itself stays Proposed.

## Context

Two product HALs need two services from their MCU port that kb-core has no contract for:

| Need | Who | Today |
| --- | --- | --- |
| A CAN controller a protocol stack can run: acceptance filters, bus state and error counters, a bus-off policy, a send that never waits, received frames delivered from the interrupt with a time stamp | the CANopen device of ADR-0038 on the Vortex board (ESP32-C6, TWAI); later a CANopen device on STM32 (FDCAN) | `CanBus` only: a blocking `Send(frame, timeout)` and `Receive(frame, timeout)`. Both ports already have a class that reads state and counters and recovers from bus-off, each with its own types |
| Small records that survive a reset, written without tearing | Nefas settings (STM32H7 flash, the fatal platform part), Vortex settings (ESP NVS), the CANopen store and restore objects 0x1010 and 0x1011 | nothing |

What the CANopen device needs from the controller (CANopenNode's driver interface, ADR-0038 point 3, and the earlier
firmware's lessons): filters for its standard identifiers (NMT, SYNC, RPDO, SDO request, heartbeat consumer, LSS);
the fault-confinement state and both counters for its error register and EMCY (warning, passive, bus-off, receive
overflow); a send that returns at once when the hardware has no slot, so the stack keeps the frame and retries; one
receive owner, fed by the interrupt through a ring, never by stack code in the interrupt (ADR-0009 point 7).

What the hardware offers: FDCAN has a transmit FIFO with a free level, up to 128 (H7) or 28 (G4) standard filter
elements, a receive FIFO with an overrun flag, protocol status (warning, passive, bus-off), the TEC and REC, and a
timestamp counter; bus-off sets INIT, and clearing it starts the 128 x 11 recessive-bit recovery. TWAI has one
transmit buffer behind the driver's queue, one or two acceptance code/mask filters, alerts for every state change,
the TEC and REC, listen-only and no-acknowledge modes, and a recovery the application starts. Neither has a hardware
time stamp the other could match, so the contract asks for the port's monotonic clock.

What a settings store needs (design studies of both boards' earlier firmware): records by name (the dual-core
board kept application, calibration and configuration as three keyed NVS blobs); flash and NVS writes stall
cache-resident code, so the motor board refused storage while the drive was in Operation Enabled; a write cut by a
power loss must leave the previous settings readable; and the caller must be able to tell "never written" (use the
defaults) from "written and lost" (a fault to report).

## Decision

### 1. `CanController`: the controller a protocol stack runs

`kb/interfaces/can_controller.hpp`, concept `kb::iface::CanController`, `CanControllerRef`, host fake
`FakeCanController`. Members, all `noexcept`:

| Member | Meaning |
| --- | --- |
| `Status Configure(const CanControllerConfig&, span<const CanFilter>, CanRxSinkRef)` | bit rate, mode (`Normal`, `ListenOnly`, `Loopback`), bus-off policy (`Automatic`, `Manual`), 1 to 32 filters, the receive sink; only while stopped |
| `Status Start()`, `Status Stop()` | join and leave the bus; both idempotent |
| `Status TrySend(const CanFrame&)` | `Ok` queued, `Full` no slot (nothing queued), `BusError` bus-off or recovering, `NotReady` not on the bus; never waits |
| `uint32_t TxFree() const` | free transmit slots |
| `CanControllerStatus BusStatus() const` | state (`Stopped`, `ErrorActive`, `ErrorWarning`, `ErrorPassive`, `BusOff`, `Recovering`), TEC, REC, frames lost, bus-off entries |
| `Status StartRecovery()` | starts the bus-off recovery; never waits |

Rules every port keeps (the header's table and promises are the full statement):

- **Receive goes to a caller-owned sink from the interrupt**, in arrival order, each frame with its reception time on
  the port's monotonic clock. The sink is a `CanRxSink` (`bool Push(const CanRxFrame&) noexcept`) behind a
  `CanRxSinkRef`; `CanRxRing<N>` is the wait-free ring a stack's owner context drains (the `CanRxRing` of ADR-0038
  lives here, so every CAN consumer can use it). A refused frame and a hardware overrun are counted in `rx_lost`.
- **The filters are read during `Configure` only.** The span need not outlive the call (the port programs the
  hardware filters or copies them); the sink does outlive it. `CanConfigCheck` also refuses a mode or bus-off policy
  that is not an enumerator.
- **`rx_lost` is read by the owner while the interrupt counts it.** The port keeps it in an atomic (or reads it with
  one 32-bit load), so `BusStatus()` never returns a torn value.
- **Filters may widen, never narrow.** A port delivers every frame that matches a filter and may deliver more (TWAI
  has one mask); the consumer checks identifiers again (CANopenNode does).
- **Frames leave in the order queued**, so a segmented transfer is never reordered.
- **One owner context calls every member**; only the sink's `Push` runs in the interrupt.
- `CanConfigCheck`, `CanFilterMatches`, `CanFiltersMatch`, `IsValidCanFrame` and `CanIdLimit` are shared, so every
  port answers the same arguments the same way.

`CanBus` stays for simple blocking users. A port may satisfy both; while a sink is configured, frames go to the sink.
Classic CAN only; CAN FD is a later amendment (a second frame type, a data-phase bit rate).

### 2. `BlobStore`: records that survive a reset, all or nothing, behind a gate

`kb/interfaces/blob_store.hpp`, concept `kb::iface::BlobStore`, `BlobStoreRef`, host fake `FakeBlobStore`:

| Member | Meaning |
| --- | --- |
| `Result<size_t> Read(BlobKey, span<uint8_t>)` | the newest committed record; `Empty` (none), `CrcMismatch` (started or stored, no intact copy), `OutOfRange` (buffer too short) |
| `Status Write(BlobKey, span<const uint8_t>, WriteGateRef)` | replaces the record; `NotPermitted` when the gate is shut, `OutOfRange` above the capacity |
| `Status Erase(BlobKey, WriteGateRef)` | removes the record, the same way |
| `size_t Capacity(BlobKey) const` | the largest record of the key; 0 for an unknown key |

- **All or nothing.** After a reset or a power cut at any instant of a `Write` or `Erase`, `Read` gives the record
  from before or the new one, never a mix and never an older record.
- **The gate is the caller's, passed to every write.** A `WriteGate` (`bool IsOpen() const noexcept`) behind a
  `WriteGateRef` is asked before every step that can stall the core; a shut gate stops the call and keeps the old
  record. The HAL decides what "safe to stall" means (Nefas: no valve energised and the cm7 loop idle; Vortex: the
  drive not in Operation Enabled, which is ADR-0038's storage rule). kb-core ships no always-open gate.
- **Blocking, bounded by the port's documented worst case, one owner context, never real time.** A non-blocking
  form (`Start`/`Poll`, as ADR-0016) is added only when a HAL measures that a service context cannot wait.
- Keys are 16-bit names a HAL assigns (a settings section, a CANopen storage group); the record format inside is
  the HAL's, versioned by the HAL.

### 3. `TwoCopyBlobStore`: the shared implementation for raw flash

`kb/interfaces/two_copy_blob_store.hpp`: `TwoCopyBlobStore<Medium>` is a `BlobStore` over any `BlobMedium`
(`Erase(offset, bytes)`, `Program(offset, data)`, `Read(offset, out)`, `kProgramUnit` 1 to 32, `kEraseUnit`, the
smallest range one erase changes, and `kBlank`, the value of an erased byte, 0xFF for NOR flash). A port gives it a
medium and a layout (for each key, two copies at fixed offsets), checked once by
`BlobLayoutValid(layout, kProgramUnit, kEraseUnit)`: every copy starts on an erase unit and is a whole number of erase
units long, so the two copies of a key never share an erase unit. The check is there because a sector erase of one
copy that also wiped the other would leave no record at all; a port with sectors of different sizes passes the
largest unit its copies use and places them on its sector map. The fake erases whole units, so a test of a layout
that shares a unit loses both copies, and `blob_layout_one_erase_unit.cpp` is the compile-fail test of the check.

- Each copy holds one record: magic `KBLB`, a 32-bit sequence, the length, the kind (data or tombstone) and a
  CRC-32C over the header and payload; the header region is 20 bytes rounded up to the program unit.
- A write never touches the newest intact copy: erase the other copy, program the payload, program the header
  (the commit), each step behind the gate, then read the record back (`Fault` when it does not match). The newer copy
  is the one ahead in serial-number order, so the sequence may wrap.
- `Erase` writes a tombstone the same way, so an interrupted erase gives the old record.
- `Read` gives `Empty` only when both headers are blank; any other state with no intact copy is `CrcMismatch`, so a
  HAL can tell a fresh part from a lost record. When only the newest copy decays (it was read and does not match),
  `Read` gives the record before it; the next `Write` replaces the decayed copy. A payload that matches at the
  check and not at the copy-out falls back to the other intact copy the same way.
- **A read that fails is not a lost copy.** A medium read error (a status), or a read that disturbed a byte, says
  nothing about the data: the unreadable copy may be the newest, and treating it as "not intact" would let `Write`
  erase it and leave the older record after a power cut. So a copy that does not match is read a second time (two
  different answers are `Fault`), and any medium status or `Fault` while inspecting stops the call: `Write` and
  `Erase` return it before erasing anything, and `Read` returns it instead of an older record. A copy that cannot be
  read at all blocks writes until the medium reads it again; that is the price of never going back to an older
  record, and the status says why.

The logic is in kb-core because it is the part that must be right once: both ports and every HAL test run the same
code, and the host tests cut the power at every byte of a write and an erase for program units 1, 8 and 32.

### 4. How a port implements them

| Port | `CanController` | `BlobStore` |
| --- | --- | --- |
| port-stm32 | FDCAN in classic mode: `Configure` programs the standard filter elements (or one accept-all element above the hardware count) and the bus-off policy, with INIT set; the RX FIFO 0 new-message and overrun interrupts push each frame with the clock read at entry and count overruns and refusals; `TrySend` checks the TX FIFO free level and returns `Full` at 0; `BusStatus` reads PSR and ECR; `Automatic` clears INIT from the bus-off interrupt, `Manual` waits for `StartRecovery`. The existing `kb::port::stm32::CanController` keeps `CanBus` and adds these members | `TwoCopyBlobStore` over a flash medium on a reserved bank-2 sector range (program unit 32 on H7, 8 on G4; erase unit one sector on H7, one page on G4), with the layout from the board tree; the medium refuses ranges outside the reservation |
| port-esp32 | TWAI: `Configure` computes one acceptance code and mask that covers every filter (widening) and installs the driver stopped; the receive path pushes from the driver's interrupt callback (or its receive task on the legacy API) with the clock read there; `TrySend` uses a zero-tick transmit; alerts give the state, `Automatic` starts the recovery from the bus-off alert | NVS directly (an NVS entry write is power safe): a namespace per store, the key as an NVS key name; `Write` asks the gate before `nvs_set_blob` (which writes the entry) and asks again before `nvs_commit`, each a step that can stall the core; `Erase` is the same with `nvs_erase_key`; `Read` maps "not found" to `Empty` |
| host | `FakeCanController` (a simulated bus) | `FakeBlobStore`, or `TwoCopyBlobStore` over `FakeBlobMedium` with power cuts |

Each port `static_assert`s the concepts beside its classes and runs the contract's result table in its own host
tests over its SDK fake.

## Consequences

- The CANopen device of ADR-0038 gets the controller and store it named, and its glue can be tested against
  `FakeCanController` before any port implements the contract.
- Nefas settings (N11) and the Vortex store are written once against `BlobStore`; their power-cut tests run on the
  host against the same code port-stm32 ships.
- The two ports gain members with the same names and answers; port-specific extras (blocking `Recover(timeout)`,
  timing) stay port members.
- An addition to the interface: a minor version, and the CHANGELOG `Interface change` entry ADR-0040 asks for.
- `TwoCopyBlobStore` adds generated and hand mutants to the interfaces part; a format change is a breaking change of
  stored data and needs a migration note.

## Alternatives considered

| Option | Why not |
| --- | --- |
| Extend `CanBus` | Its blocking `Receive` and `Send(timeout)` are what a stack must not call; changing them breaks every user |
| `TrySend` with a timeout | A stack's owner context must never block on the bus (ADR-0038 point 4) |
| A pull API (`TryReceive`) instead of a sink | Frames would wait in the port's buffer with a second overflow rule; the sink puts the one ring where the consumer owns it, as ADR-0038 point 3 asks |
| The gate installed in the store at construction | Hides from the reader of a write call that it can be refused; a store would hold a pointer into the HAL for its whole life |
| An always-open gate in kb-core | Makes the unsafe call the easiest one |
| A journal (append-only log) store | More wear levelling than settings need, more states to test; two copies per key are enough for records written a few times a day |
| The two-copy logic in each port | Two implementations of the part that must not tear, tested twice |
