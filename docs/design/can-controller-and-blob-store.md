# CAN controller and blob store

Two port contracts in `kb::interfaces` ([ADR-0042](../adr/ADR-0042-can-controller-and-blob-store.md)):
`CanController`, the CAN controller a protocol stack runs (the CANopen device of ADR-0038), and `BlobStore`, small
records that survive a reset (settings, the CANopen store). Both are used by HALs and ports only, like every
contract. The headers hold the full result tables; this page shows how the pieces fit.

```cpp
#include "kb/interfaces/interfaces.hpp"   // or can_controller.hpp, blob_store.hpp, two_copy_blob_store.hpp
```

## CanController

| Piece | What it is |
| --- | --- |
| `CanController` | the concept: `Configure`, `Start`, `Stop`, `TrySend`, `TxFree`, `BusStatus`, `StartRecovery` |
| `CanControllerConfig` | bit rate, `CanMode` (`Normal`, `ListenOnly`, `Loopback`), `CanBusOffPolicy` (`Automatic`, `Manual`) |
| `CanFilter` | identifier, mask, width; a zero mask accepts every frame of that width |
| `CanRxFrame` | a received frame and its reception time on the port's monotonic clock |
| `CanRxSink`, `CanRxSinkRef` | where the controller's interrupt pushes frames (`bool Push(const CanRxFrame&)`) |
| `CanRxRing<N>` | the caller-owned wait-free ring a stack drains |
| `CanControllerStatus` | bus state, TEC, REC, frames lost, bus-off entries |
| `CanConfigCheck`, `CanFilterMatches`, `CanFiltersMatch`, `IsValidCanFrame`, `CanIdLimit` | shared rules every port applies the same way |
| `CanControllerRef` | run-time choice of a controller |
| `host::FakeCanController` | a simulated bus for host tests |

### Lifecycle

| State | Enter by | `TrySend` | Frames reach the sink |
| --- | --- | --- | --- |
| Unconfigured | construction | `NotReady` | no |
| Stopped | `Configure` (only from here or Unconfigured), `Stop` | `NotReady` | no |
| ErrorActive, ErrorWarning, ErrorPassive | `Start`; counters below 96, at 96, at 128 | `Ok` or `Full` | yes |
| BusOff | TEC above 255 with `Manual` | `BusError` | no |
| Recovering | bus-off with `Automatic`, or `StartRecovery` | `BusError` | no |

Recovery ends in ErrorActive with both counters at 0. `rx_lost` and `bus_off_count` count from `Configure`.

### A stack's owner context

```cpp
kb::iface::CanRxRing<32> rx;                       // owned by the stack, drained by its owner context
constexpr std::array<kb::iface::CanFilter, 3> kFilters{{
    {.id = 0x000, .mask = 0x7FF},                  // NMT
    {.id = 0x080, .mask = 0x7FF},                  // SYNC
    {.id = 0x600 + kNodeId, .mask = 0x7FF},        // SDO request
}};

kb::Status Open(kb::iface::CanControllerRef can) noexcept {
  kb::Status s = can.Configure({.bitrate = 500000, .bus_off = kb::iface::CanBusOffPolicy::Automatic}, kFilters,
                               kb::iface::CanRxSinkRef{rx});
  return (s == kb::Status::Ok) ? can.Start() : s;
}

void Service(kb::iface::CanControllerRef can) noexcept {
  kb::iface::CanRxFrame f{};
  while (rx.Pop(f)) {
    if (kb::iface::CanFiltersMatch(kFilters, f.frame)) { /* hand to the stack */ }  // the port may widen
  }
  if (can.TrySend(next) == kb::Status::Full) { /* keep it; retry on the next Service */ }
  const kb::iface::CanControllerStatus st = can.BusStatus();  // error register, EMCY, bus-off
}
```

The controller never waits: a full transmit FIFO answers `Full` at once and the stack keeps the frame. The filters
span is read during `Configure` only; the sink must outlive the configuration. Only the
sink's `Push` runs in the interrupt; every member is called from the one owner context.

## BlobStore

| Piece | What it is |
| --- | --- |
| `BlobStore` | the concept: `Read`, `Write`, `Erase`, `Capacity` by `BlobKey` (16 bits) |
| `WriteGate`, `WriteGateRef` | what the writer passes: `bool IsOpen() const`, asked before every step that can stall the core |
| `BlobStoreRef` | run-time choice of a store |
| `TwoCopyBlobStore<Medium>` | a `BlobStore` over raw flash or EEPROM: two CRC-checked copies per key |
| `BlobMedium`, `BlobSlot`, `BlobLayoutValid` | what a port supplies to `TwoCopyBlobStore`: the medium and the layout |
| `host::FakeBlobStore`, `FakeBlobMedium`, `FakeWriteGate` | the host store, flash with power-cut and error injection, a gate |

| `Read` result | Means | A settings manager |
| --- | --- | --- |
| `Ok` | the newest committed record | checks its own version, uses it |
| `Empty` | never written, or erased | uses the defaults |
| `CrcMismatch` | written, and no intact copy is left | uses the defaults and reports a fault |
| `OutOfRange` | the buffer is shorter than the record | a programming error |

### Writing behind a gate

```cpp
struct DriveIdleGate {                              // the HAL decides when a stall is safe
  const DriveSnapshot* drive;
  bool IsOpen() const noexcept { return !drive->operation_enabled; }
};

kb::Status Save(kb::iface::BlobStoreRef store, std::span<const uint8_t> record, const DriveIdleGate& gate) noexcept {
  return store.Write(kSettingsKey, record, kb::iface::WriteGateRef{gate});   // NotPermitted while the drive runs
}
```

A write is all or nothing: a reset or power cut at any instant leaves the record from before or the new one.
Calls block for the port's worst case (a flash sector erase can take more than a second): call them from a service
context.

### TwoCopyBlobStore on a port's flash

```cpp
class BankTwoFlash {                                // the port's medium
public:
  static constexpr uint32_t kProgramUnit = 32;      // one H7 flash word
  static constexpr uint32_t kEraseUnit = 0x20000;   // one 128 KiB sector
  static constexpr uint8_t kBlank = 0xFF;           // an erased flash byte
  kb::Status Erase(uint32_t offset, uint32_t bytes) noexcept;
  kb::Status Program(uint32_t offset, std::span<const uint8_t> data) noexcept;
  kb::Status Read(uint32_t offset, std::span<uint8_t> out) noexcept;
};
constexpr std::array<kb::iface::BlobSlot, 1> kLayout{{
    {.key = 1, .copy_a = 0x00000, .copy_b = 0x20000, .copy_bytes = 0x20000},   // two 128 KiB sectors
}};
static_assert(kb::iface::BlobLayoutValid(kLayout, BankTwoFlash::kProgramUnit, BankTwoFlash::kEraseUnit));
BankTwoFlash flash;
kb::iface::TwoCopyBlobStore<BankTwoFlash> settings{flash, kLayout};
```

Each copy starts on an erase unit and is a whole number of them (the check refuses a layout in which two copies share
one: erasing one would wipe the other). Each copy is a record: magic `KBLB`, sequence, length, kind (data or
tombstone), CRC-32C, then the payload after a header region of 20 bytes rounded up to the program unit. A write erases
the copy that is not the newest intact one, programs the payload, then the header (the commit), asking the gate before
each step, and reads the record back. `Erase` writes a tombstone the same way. A read that fails or is disturbed stops
the call with the medium's status (or `Fault`) before anything is erased, and `Read` returns that status rather than
an older record. The tests cut the power at every byte of a write and an erase for program units 1, 8 and 32 and read
the old or the new record every time.

## Tests

`components/lib/interfaces/tests/test_can_controller.cpp` and `test_blob_store.cpp`, the compile-fail tests
`can_send_with_timeout.cpp`, `blob_write_without_gate.cpp` and `blob_layout_one_erase_unit.cpp`, and the hand mutants
`IF-nn` in `tools/mutants/interfaces.txt`.
