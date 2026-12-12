# Changelog

All notable changes to kb-core. One version covers every part ([versioning](docs/versioning.md)); each release
lists its changes per part, the ESP32 port and its driver pins. The format follows
[Keep a Changelog](https://keepachangelog.com/), and the project uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Changed

- **`kb dt`: ESP32-S3 SoC tree now checks.** `dts/xtensa/xtensa.dtsi` joined `tools/kb/data/dt/zephyr-paths.txt`
  (the preprocessor stopped at that include); KB-DT-CAP-004 accepts a plain memory node wholly inside a larger plain
  one as a carve-out (the shared memory of the S3 tree inside SRAM1). Equal ranges and partial overlaps are still
  errors.
- **tmc9660 binding: stops.** `StopShortBrake` now brakes without asserting DRV_EN and without being refused by a
  latched GENERAL flag; with DRV_EN low or a latched gate-driver flag it coasts and is Confirmed as a coast
  (before: Unconfirmed with `Fault`, nothing written). In register mode `StopCoast` and `StopShortBrake` are Confirmed
  with the `Identity` proof (before: Unconfirmed, `Unsupported`); the short brake coasts there.
  `StopShortBrakeApplied()` returns the mode read back.

### Added

- **`kb sbom` of a schema-2 image, `kb sbom diff`, `kb export`, `kb scope`, driver-pin rule**: `kb sbom` accepts a
  schema-2 lock and writes a deterministic CycloneDX SBOM of the whole image (kb-core, drivers, board support, ports,
  kb-boot, RTOS, SDK, toolchain; pinned versions, commits, lock and catalogue SHA-256). `kb sbom diff OLD NEW` lists
  added, removed and changed components as text or JSON (`--exit-code`: 3 when they differ). `kb export LOCK
  --archive DIR|FILE.tar.gz` writes a reproducible source archive of the pinned sources (read from the pinned commits,
  sorted, fixed time and owner, no `.git`) and a manifest with SHA-256 per file and for the archive. `kb scope LOCK`
  prints which parts a safety, MISRA or coverage claim covers. `kb verify` and `kb export` refuse a lock whose drivers
  are not kb-core's own pins (`KB-IMG-V06`, `KB-EXP-002`). Tools only: no interface change. No JavaScript twin yet
  (the resolver page has no schema-2 front end). Page: `docs/design/image-lock.md`.
- **`kb dt export`: memory-map views of the devicetree.** Writes `kb_dt_partitions.json` (the input of kb-boot's
  `kbmap.py dt-regions`), `partitions.csv` for ESP-IDF (from the new `kb,esp-type` and `kb,esp-subtype` partition
  properties), a linker `MEMORY` fragment and a memory-map table per domain; `--check` fails on a stale file. Golden
  files of the two-domain test board. Tools only.
- **`kb dt gen`: capabilities from the devicetree (ADR-0034, provisional)**: merges the layers in order (host
  preprocessor with the Zephyr flags but without `-P`, so findings keep file and line; the vendored `dtlib`) and writes
  `kb_dt_<domain>.hpp` per `kb,owner` domain: `kb::dt::caps` (cores, core kind, FPU, flash size and erase/write units,
  CAN controller count, CRC/RNG/hash/AES engines) and `kb::dt::mem` (RAM regions with cache policy, DMA reach and
  retention). `--check` fails on a stale header. Data in `tools/kb/data/caps/` (core and engine compatibles, all
  `verified: false` until checked against the pinned Zephyr tree). Golden headers of two test boards, compiled as
  C++20 in the tests. Tools only: no interface change. Design: `docs/design/dt-capabilities.md`.
- **`kb dt` checked against the pinned Zephyr tree**: the compatibles of `tools/kb/data/caps/` carry `verified`
  and the file they were found in (`KB_DT_ZEPHYR=<fetch folder>` runs the check in the tests); memory addresses are
  translated through `ranges`; `arm,dtcm`, `arm,itcm` and `st,stm32-backup-sram` count as RAM; a child memory node
  of a RAM block is not an overlap; a domain runs from the `soc-nv-flash` it owns (one bank per core); a RISC-V
  core's FPU comes from `riscv,isa-extensions`.
- **Partitions and layout rules in `kb dt` (provisional)**: `kb_dt_<domain>.hpp` gains `kb::dt::mem::kPartitions`
  from `fixed-partitions` nodes; `kb dt check` always runs `KB-DT-CAP-003` (partition erase alignment, fit in its
  flash, overlap, distinct labels) and the proposed `KB-DT-CAP-004` (RAM regions overlap unless a
  `kb,memory-region` is a carve-out of a plain memory node); `--requires` becomes optional.
- **`kb dt fetch` (ADR-0034 point 6)**: sparse, shallow clone of the Zephyr paths in
  `tools/kb/data/dt/zephyr-paths.txt` at the commit `third_party/python-devicetree/VENDOR.yml` pins, into a new folder
  outside the repository; a moved tag is refused; `kb-dt-fetch.lock.json` records repository, tag, commit and every
  file's SHA-256, and `--verify` checks it. Tested against a local repository (no network in the tests).
- **`kb dt check`: `KB-DT-CAP-001` and `-002` (provisional)**: a HAL's `requires.yaml` (per-domain needs: cores, FPU,
  CAN count, CRC/RNG/hash/AES, flash geometry, DMA-capable, non-cacheable and retained regions) against the merged
  tree, and with `--image` the domains each core runs against `max_domains_per_core`. Each finding names the line of
  the need and the tree nodes with their file and line; exit 0 clean, 1 findings, 2 bad input; `--json`.

- **`kb::canopen` device node over CANopenNode (ADR-0038 points 2 to 5, K10; experimental)**:
  `kb/canopen/device_node.hpp` (`DeviceNode`: node id, bit rate, a `CanControllerRef`, a caller-owned `CanRxRing` and
  a const `OdBinding`; `Start`, `Step(now)`, `Stop`, `Snapshot`, `TakeApplicationReset`) and
  `kb/canopen/od_binding.hpp` (`OdBinding`, `OdU32Ref`, `OdAccess`). CANopenNode v4.1 is SOUP: the pinned submodule
  `third_party/canopennode`, built as the static library `kb_canopen_stack` only when `KB_PARTS` includes `canopen`
  and the submodule is checked out, with static allocation only (`CO_USE_GLOBALS`; a build gate on `nm -u` and a host
  test that counts allocations show no heap use). Built objects: NMT slave and heartbeat producer, heartbeat consumer,
  SDO server (expedited and segmented), EMCY producer, SYNC consumer, RPDO and TPDO; not built: SDO client, NMT
  master, gateway, TIME, LEDs, LSS, storage. Only the files of `components/lib/canopen/boundary/` include its headers
  (`co_driver_kb.cpp`: the driver API over `CanController`, a send that never blocks; `device_node.cpp`;
  `CO_driver_target.h`); no stack type is in a public header. One node per image (the stack's objects are globals): a
  second `Start` answers `Busy`. The object dictionary is a hand-written stand-in in the generator's output format
  (0x1000, 0x1001, 0x1005, 0x1006, 0x1014, 0x1016, 0x1017, 0x1018 and a manufacturer object at 0x2000 bound to the
  HAL); the generator is K11. The device node tests run CANopenNode: they run in the build container and on the CI
  runners and are built but not run on a development host. Hand mutants `CO-27` to `CO-42`; deviation records
  `DEV-KBC-005` and `DEV-KBC-006`; `docs/assurance/soup.md`, `NOTICE`, the vulnerability scan scope, the release SBOM
  and the include rules know the new SOUP item.
- **tmc9660 binding: the stops follow the driver's `ShortBrake()` and `IsDriveOff()`** (needs the driver release that
  has them; `driver-tmc9660` is now pinned to `v0.1.0-rc.3`, commit `2ab090b6532f`, in `drivers.lock.yml`,
  `catalog/compat.yml` and the submodule). `StopShortBrake` no longer goes through `EnableDrive()`:
  it never asserts DRV_EN, a latched GENERAL flag does not refuse it, and with DRV_EN low or a latched gate-driver flag
  it coasts and confirms the coast. The two stops in register mode read both energising registers and the chip
  identity back (`Identity` proof) instead of returning `Unsupported`. `NoDevice` (a floating identity) maps to
  `kb::Status::NoDevice`.

## [0.1.0-rc.4] - 2026-12-06

The fourth release candidate: the product-HAL contracts of ADR-0041 and ADR-0042 (`CanController`, `BlobStore`, the
layout fingerprint, `ReadingCell`, `CommandCell`, the safe-worker stop round, peer freshness, and feature parts with a
`Readiness` verdict in `kb::runtime`). The runtime additions are experimental. APIs may still change before 0.1.0.

### Added

- **`kb::canopen` and the CiA 402 tables (ADR-0038 point 6, K9; experimental)**: a new header-only part
  `components/lib/canopen` (`kb::canopen`, depends on `kb::utils`, HAL only) with `kb/canopen/cia402.hpp`: the eight
  device states, controlword decoding (the commands by mask, fault reset on the rising edge of bit 7), transitions 0
  to 16 as one `constexpr` table (`Next()` gives the transition, the target state and the action the drive must do),
  the statusword of the **applied** state with the observed flags (`Statusword()`, `StateOfStatusword()`), the option
  codes 0x605A to 0x605E and 0x6007 as data (`StopKindFor()`, `StopKindOrCoast()`, `AbortConnectionTrigger()`;
  the slow-down and quick-stop ramps are told apart; the current-limit and voltage-limit codes are refused) and the
  operation modes with the 0x6502 bitmap. A stop (disable voltage, quick stop, shutdown, disable operation) is never
  refused, whatever bit 7 says.
  No heap, no virtual, no stack
  type. Tests cover every 16-bit controlword, every (state, trigger, option) pair, every statusword and every option
  code; hand mutants `CO-01` to `CO-26` (`tools/mutants/canopen.txt`) and three recorded equivalents. The part is
  registered in CMake, the layout list, the include rules, the mutation paths and the standalone matrix.

- **Interface change: `CanController` and `BlobStore` contracts** (ADR-0042, accepted): two port contracts for the
  product HALs and the CANopen device of ADR-0038. `CanController` (`kb/interfaces/can_controller.hpp`): `Configure`
  (bit rate, mode, bus-off policy, up to 32 acceptance filters, a receive sink) while stopped, `Start`, `Stop`, a
  `TrySend` that never waits (`Full` when no slot is free), `TxFree`, `BusStatus` (state, TEC, REC, frames lost,
  bus-off entries) and `StartRecovery`; received frames go from the interrupt into a caller-owned `CanRxSink` with a
  time stamp (`CanRxRing<N>`, `CanRxSinkRef`); `CanConfigCheck`, `CanFilterMatches`, `CanFiltersMatch`,
  `IsValidCanFrame` and `CanIdLimit` are shared by every port. `BlobStore` (`kb/interfaces/blob_store.hpp`): `Read`,
  `Write`, `Erase`, `Capacity` by 16-bit key, all or nothing, with a caller's `WriteGate` (`WriteGateRef`) asked
  before every step that can stall the core (`NotPermitted` when shut). `TwoCopyBlobStore<Medium>`
  (`kb/interfaces/two_copy_blob_store.hpp`): a `BlobStore` over raw flash or EEPROM with two CRC-32C copies per key,
  tombstones for erase and a read-back after every write, and a read that fails stops a write before it erases;
  `BlobMedium` (program unit, erase unit, blank byte), `BlobSlot`, `BlobLayoutValid` (refuses two copies in one
  erase unit).
  `CanControllerRef` and `BlobStoreRef` in `refs.hpp`. Host fakes `FakeCanController`, `FakeBlobMedium` (power cut
  after any byte), `FakeWriteGate` and `FakeBlobStore`; tests of every result, a power cut at every byte of a write
  and an erase, three compile-fail tests, and hand mutants `IF-01` to `IF-14` (`tools/mutants/interfaces.txt`). Ports
  implement both next (port-stm32 FDCAN and flash, port-esp32 TWAI and NVS); nothing existing changes.

- **`kb_layout_fingerprint` (ADR-0041 point 1, G8; experimental)**: `cmake/kb_layout_fingerprint.cmake` hashes the
  quoted-include closure of the header that defines a HAL's shared-region struct and generates
  `kb::generated::kLayoutFingerprint`, the value both images pass as `RegionHeader.version`. An unresolved quoted
  include is a configure error. Installed with the package; script tests in `tests/cmake/`
  (`ctest -R kb_layout_fingerprint`). No C++ added.
- **`kb::runtime::ReadingCell<T>` (ADR-0041 point 3, G3; experimental)**: `kb/runtime/reading_cell.hpp` carries a
  producer's `kb::Reading<T>` across a `SnapshotCell` as padding-free words (`ToCell`), and `FromCell` merges the
  reader's freshness verdict with the producer's quality reason (table in the ADR); `sample_seq` and the 64-bit
  sample time stay the producer's. A padded `T`, or one that is not a whole number of words, does not compile.
- **`kb::runtime::CommandCell<T>` (ADR-0041 point 5, G10, Q45; experimental)**: `kb/runtime/command_cell.hpp` gives a
  latest-wins command with acknowledgement: `CommandSender::Submit` returns `Pending{seq}`, `CommandReceiver::Take`
  returns each new command once, and `Poll(ticket, CommandAck)` reads `Done(status)` once the receiver called
  `ack.Complete(status)`, `Lost(Busy)` when a newer command was applied (the older effect cannot be proved), or
  `Pending`. Sequence 0 is skipped on wrap. `Attach(epoch, ack)` moves the epoch up until it differs from the cell's and
  the ack's and returns the one used, so a restarted sender at a lower sequence is heard and an ack of its old run is
  never read as `Done` or `Lost`; the epoch source must survive the sender's cold boot or be unique per boot. `Submit`
  before `Attach` is refused; a restarted receiver skips the waiting command. A padded `Command<T>` does not compile.

### Changed (experimental)

- **`kb::runtime`: what a stop round reports, and how a held authority ends** (ADR-0041 point 2: G4, G5, Q46).
  `SafeProgress` gains `first_target`, `worker` (set by a `SafeWorker`) and `operator_releases` (`ContextStatus`
  grows by four bytes); `SafeRound` uses its three reserved bytes for `overdue`, `first_context` and `first_target`
  (`DomainStatus` keeps its size, a default `SafeRound` now reads `kNone` for both indexes); `PresenceHub` gains
  `SafeRow`, `PeerSafeRow` and `ContextsWithoutWorker`, and `ExpectEveryOwnerContextHasWorker` is a host-test helper.
  A context without the worker mark is late at once. `SafeWorker<R, N>` gains a `ReleasePolicy` argument (default
  `RestartOnly`); `OperatorInService` adds `OperatorRelease(now)`, which closes an overdue round with every `Pending`
  target `Unconfirmed`, covers the trips the last `Step()` saw and reads the line again, so a trip that landed since
  holds the `Authority` at once (the counter `operator_releases` saturates). A context has at most 254 targets and a
  table at most 254 contexts in total (`static_assert`).
- **`kb::runtime`: freshness of peers and contexts from the hub** (ADR-0041 point 4, G9). `PresenceHub` gains
  `PeerFreshness(domain)` and `ContextFreshness(context)`, each a `Freshness{quality, age_us}`: the policy's verdict
  and the time since the cell's sequence last moved, as of the last `Refresh()`; the caller compares `age_us` with its
  own window. A cell never heard (or one this image cannot reach) reads `NotYet` with `kNoAge`; a value outside the
  table reads `Failed` with `kNoAge`. O(1), no cell access; the hub grows by eight bytes.
- **`kb::runtime`: feature parts and `Readiness()`** (ADR-0041 point 6, G6). `PartSpec` gains `kind` (`PartKind::Plant`,
  the default, or `PartKind::Feature`; `PartSpec` grows from 20 to 24 bytes, in flash), and `PresenceHub` gains
  `Readiness()`, a `ReadyState`: `Starting` while a fitted plant part of the hub's domain is `Probing` or `Blocked`,
  `Ready` when all are `Ok`, `Degraded` otherwise; a feature part and a `NotFitted` part never change it. Two new table
  rules, each a compile error naming it: a fatal part is a `Plant`; a `Plant` part does not depend on a `Feature`.
  Compile-fail tests `table_fatal_feature` and `table_plant_on_feature`; mutants RT-68 to RT-83.

## [0.1.0-rc.3] - 2026-12-05

The third release candidate: the compiler floor is GCC 11, atomics work on every core (ADR-0039), the interface is
named and guarded (ADR-0040), the decision records have their statuses, `kb::runtime` is marked experimental, and pull
requests mutate only the code they change. APIs may still change before 0.1.0.

### Changed

- **`kb::runtime` and its vocabulary are experimental** (`kb/utils/reading.hpp`, `outcome.hpp`, `presence.hpp`,
  `words.hpp`) until Nefas N0 to N2 run on the bench and one ESP32 HAL composition builds against the same tag:
  breaking changes may land in any release candidate and are listed under a `Changed (experimental)` heading, not as
  interface changes (`docs/versioning.md`, "Experimental parts"). Marked in the runtime README, the part tables, the
  umbrella header and the four vocabulary headers (comments only; no macro, no `[[deprecated]]`, no build switch).
- **Decision records accepted** (owner, 2026-12-05): ADR-0016 (accepted), ADR-0034 and ADR-0036 (accepted, provisional
  until K7 v1), ADR-0035 (accepted, provisional until the second BSP; `generated/` is the tool's output byte for byte,
  patches apply at build time, `KB-BSP-008` may run in private CI, `kb bsp` and the interface package are marked
  planned), ADR-0037 (accepted, provisional until Nefas stage C; its code listings moved to
  `components/lib/runtime/README.md`; `kb,stop-kind` added to its point 8). ADR-0038 stays Proposed, deferred until
  Vortex V5, SOUP home kb-core. Merged code sits only under Accepted records; new cross-references name the series
  (`HB-nnnn`, `KB-nnnn`) (`docs/adr/README.md`).
- **No safety class is claimed** (ADR-0011 amendment): `kb::runtime` provides safety-mechanism building blocks, not a
  safety layer. The README no longer says "built for IEC 62304 Class C evidence".
- **The parts are named once** in `tools/layout/paths.yml` (`parts:`); `AGENTS.md`, `components/lib/README.md` and
  `kb.yml` point to it, and a layout test keeps the list equal to the folders of `components/lib/`. The ports README
  says MCU ports are their own repositories (`components/ports/esp32/` is an unbuilt skeleton, removed by the move).

- **Breaking: kb-core's compiler floor is GCC 11 and Arm GCC 11** (`kb.yml`), was GCC 10. kb-core uses
  `std::bit_cast` (`kb::dma`, `kb::runtime`, `kb/utils/words.hpp`), which GCC 10 does not have, so the old floor was
  never true (LL-13). Clang 13, ESP-IDF 5.0 and the drivers' KB-CPP20 profile floors are unchanged.

### Added

- **Atomics on every core** (ADR-0039, accepted; points 1 and 2): a counter with one writer is a load and a store,
  never a read-modify-write (`Thread` step and overrun counts, `RequestChannel` skips, `Stream` counters, the
  bus-domain counters kept under the pass flag or the bus lock), so it costs the same on every core.
  `LivenessBeat` keeps the last beat in a `Seqlock<uint64_t>` whose publish count is the beat count: no 64-bit
  atomic, which was a library call on every 32-bit core. `LastBeat()` returns `kb::Result<kb::Instant>` (`Busy`
  when a beat overlapped every read attempt).
- **Read-modify-write on every core** (ADR-0039 points 3 and 4): `kb/utils/atomic_rmw.hpp` gives `FetchAdd`,
  `FetchSub`, `FetchAnd`, `FetchOr`, `Exchange` and `CompareExchange` (strong) for integers, `bool` and enums of 8 to
  32 bits: the `std::atomic` member on cores with the instructions, a load and a store under
  `kb_port_irq_save()`/`kb_port_irq_restore()` on Armv6-M, Armv8-M Baseline and RISC-V without the A extension.
  The 25 two-writer calls in DMA (`CompletionLatch`, buffers), the request channel, the bus domain, `Guarded` and
  `Authority` use it. Building `kb_parts_cross` now runs the atomics gate (`cmake/kb_atomic_gate.cmake`: `nm` on
  every cross object, failing on any `__atomic_*` or `__sync_*` call) over the header checks and the new probes
  (`components/lib/<part>/checks/atomic_probe.cpp`); `tools/lint/atomics_check.py` (preflight) fails on a direct
  `std::atomic` read-modify-write or a 64-bit atomic in the library. The runtime's `is_always_lock_free` asserts are
  gone (false on Armv6-M although its 32-bit loads and stores are single instructions); the gate replaces them.
  Ports define the mask pair (the port guide says how).
- **Interface change: `ResetReason` has its own header** (ADR-0040): `kb/utils/reset_reason.hpp`. The `Watchdog`
  contract, `WatchdogRef` and the host fake include it instead of `fault_journal.hpp`, so no contract depends on the
  journal's storage format. `fault_journal.hpp` includes it, so existing code builds unchanged.
- **The interface stays in kb-core, and changing it is deliberate** (ADR-0040): `tools/lint/interface_change.py`
  names the interface (the contracts and the `kb::utils` vocabulary they use) and fails a pull request that changes
  it without an `Interface change` entry here naming its ADR (or marked editorial). It runs in the `Changed files`
  job of `ci.yml` and in the preflight; its tests are `kb_lint_unit`.
- **ADR-0041: runtime additions from the first product HAL** (accepted, not built yet): a shared-layout
  fingerprint across both images, overdue and first-unconfirmed fields in the safe-round status, a compile-time
  release policy for `SafeWorker` (restart only in ship images), `ReadingCell<T>`, peer and context freshness,
  `CommandCell<T>` (a superseded command reads `Lost(Busy)`) and a part kind. G1, G2, G7, G11 and G12 rejected.
- **CI: a pull request mutates only the code it changes.** `ci-mutation.yml` takes `changed_only` and `base_ref` and
  passes them to ci-tools `ru-mutation` (needs ci-tools v1.30.0): the mutants on the lines the pull request adds or
  modifies, and the catalogue mutants whose line or entry is in the diff, run and are held to 100 %. `main`, tags,
  the merge queue, the label `full-ci` and a change to the build, the shared test support or the CI workflows still
  run every mutant. See `docs/testing.md`.
- **`Seqlock` carries padded values without undefined behaviour**: a `kb::utils::PaddingFree` value moves as
  32-bit words, a value with padding (many driver types have some) as `std::atomic<std::byte>` bytes, so no
  padding byte is ever turned into a number. Both paths are plain loads and stores. `PaddingFree` is now false,
  not a hard error, for a padded type. `Stamped<T>` puts the publish instant first as two words and drops
  `valid` (the publish count says whether a value exists); `StartupReport` and `NoSnapshot` are padding-free, so
  they take the word path.

- **`kb::runtime`, the product-HAL runtime part** (ADR-0037, draft): `components/lib/runtime/`, header-only, above
  `kb::handlers` (`utils <- rtos <- interfaces <- handlers <- runtime`), for the HAL only; registered in `KB_PARTS`,
  the package config, the include-checker zones and `kb.yml`. The catalogue does not list it (`HAL_ONLY_PARTS` in
  `tools/kb/platforms.py`): a HAL selects it, an image never does. Mutation testing covers it: `components/lib/runtime/inc`
  is in the mutated paths, with a hand catalogue (`tools/mutants/runtime.txt`) and `WithDriver` entries in the
  handler catalogue; the Mutation job runs in twelve shards, and each mutant runs the C++ tests only (`-LE tools`):
  the Python tool tests test no mutated code and took more than half of every mutant's run.
- **Runtime targets**: the runtime needs lock-free 32-bit atomics (its headers `static_assert` it). On Armv6-M
  (Cortex-M0, M0+) the cross build leaves it out of `kb_parts_cross` with a configure message; the planned HAL
  targets (Cortex-M4F, M7F, ESP32 Xtensa and RISC-V) all have them.
- **Runtime channels** (`snapshot_cell.hpp`, `region.hpp`, ADR-0037 point 5): plain-data cells read and written only
  through `std::atomic_ref`, so one cell works inside one image and in a region two images share. `SnapshotCell<T>`
  publishes itself under a sequence lock (a value is copied as words, at most `kMaxCellBytes`, 1024 bytes). A cell
  value must be `kb::utils::PaddingFree`, checked by the compiler; kb-core's cell rows (`PartRow`, `SafeRound`) are
  eight bytes with no padding, and a `DomainStatus` row names its root by row index;
  `SnapshotReader` keeps its own last good copy, ages it on the reader's clock from the moment it took it and returns
  a `kb::Reading<T>` that reads `Stale` when the publisher stops, also when every new copy is torn. `region.hpp`
  checks a `RegionHeader` of magic, version and size; a HAL bumps the version on every layout change.
- **`kb/utils/words.hpp`**: `ToWords`/`FromWords` (a trivially copyable value as 32-bit words through
  `std::bit_cast` and shifts, no `memcpy`) and `PaddingFree<T>` (the compiler proves every byte is a field and no
  pointer is inside). `kb::handlers::Seqlock` and the runtime cells share it, so the word packing exists once.
- **Request rings** (`request_ring.hpp`, ADR-0037 point 5): `RingCell<Req, Reply, N>` for one producer context and
  one owner; producer and consumer cannot be copied or moved. The owner copies a request out before it runs it and
  keeps completions keyed by id and owner epoch, so a reused, half-written or earlier-run record is never read as a
  result. `Post` returns `Pending{ticket}` (every id is a real ticket, 0 included) or `Refused`; `Poll(ticket,
  reply)` reads `Pending`, `Done` or `Lost` (an owner restart), and a slot is posted again only once its request
  completed.
- **SafeLine, Authority, stop lines and the safe worker** (`safe_line.hpp`, `authority.hpp`, `stop_line.hpp`,
  `safe_worker.hpp`, ADR-0037 point 6): `SafeLine<R, Self>` keeps one trip counter per requester, is never full or
  refused and returns `Pending{round}`. Stage 1 is the requester's own `CutAll()` on register-level `StopLine`s (a
  bus line does not compile) and `Authority::Revoke()`. `Authority` holds an epoch, a hold bit and a granted bit:
  only the owner grants, at the epoch it saw, and a grant is refused with `NotPermitted` while a stop holds it.
  `SafeWorker` runs stage 2 in each owner context: it holds the authority on every trip it sees, works one target
  per step, confirms a target only with a proving read-back, opens the next round at once when a trip arrived
  during a round, marks a late round `overdue` and never abandons it, and releases the hold when every trip is
  covered, then looks again, so a trip during the last stop step holds it at once. Each owner context has its own
  `Authority` and its own worker (the hold is one bit). Each context publishes its `SafeProgress`; `SafeStateOf`
  and `CombineSafe` give `Working`, `Safe` or `Unconfirmed`.
- **Part table, start runner and presence hub** (`part_table.hpp`, `start_runner.hpp`, `presence_hub.hpp`, ADR-0037
  point 4): a `constexpr` part and context table with one compile-time message per broken rule; an owner context
  must declare its step period. A start runner per owner context with five states (`NotFitted`, `Blocked`,
  `Probing`, `Serving`, `Backoff`) calls `BeginProbe()` on every attempt, gives each part its own probe budget
  counted in turns of the declared period, and probes a failed part again for ever with a doubling back-off. A
  presence hub in the safety context reads one status cell per owner context and per peer domain, derives the root
  of a `Blocked` part, reads a silent context or peer as `Probing`/`Timeout`, answers `Missing()`, combines a stop
  round over the owner contexts and reads a peer's stop round (`PeerSafeStatus`). `PresenceFromHealth` and
  `PresenceFromFailure`.
- **Product-HAL vocabulary in `kb::utils`** (ADR-0037): `reading.hpp` (`Reading<T>`, `Quality`, `NewSample`,
  `FailedSample`, `MarkStale`), `outcome.hpp` (`Outcome` of `Done`, `Pending{ticket}` or `Refused`; `Completion` of
  `Pending`, `Done` or `Lost`), `presence.hpp` (`Presence`, `PresenceEntry`, `PartSet<Part, N>`) and
  `type_erasure.hpp`. `kb::detail::ContextAs` moved there from `kb/interfaces/refs.hpp`, which now uses it;
  DEV-KBC-004 names the new file (reason and mitigation unchanged).
- **`kb::Status::NotPermitted`**: a refusal by policy (a mode whose parts are missing, a drive without authority).
  The fault journal accepts it as a known status.
- **`Watchdog` contract** (`kb/interfaces/watchdog.hpp`, ADR-0037): a concept with `WatchdogRef`, the host fake
  `FakeWatchdog` (`fake_platform.hpp`), contract tests and compile-fail tests. The reset cause uses the fault
  journal's `kb::utils::ResetReason`.
- **`OwnerHeld::WithDriver(now, fn)` and `HandlerCore::WithDriver(key, now, fn)`**: full chip access for owner code
  under the owner's hold, recorded in the handler's health at the owner step's time like a command; `fn` must be
  `noexcept` and return a driver result (`DriverFn`). `NotReady` with no call before a start, while faulted or
  without the hold. Owner code calls its handlers through `OwnerHeld`, never `Guarded`.
- **Product-HAL runtime and CANopen device decisions, drafts** (proposed, numbers provisional): ADR-0037 (the runtime
  between product HALs and handlers: `Reading`, `Outcome` and presence for applications, owner contexts, plain-data
  snapshot cells, request rings with owner-kept completions, the SafeLine priority stop, stop lines, `Authority`, a
  start runner with re-probe and recovery, core affinity in `kb::rtos`, stop-critical devicetree properties and
  checks) and ADR-0038 (a CANopen device part on CANopenNode, a CiA 402 table, the object dictionary generated from a
  product file).
- **`kb::rtos::ThreadConfig::core`** (ADR-0037, K6): `int8_t`, `-1` = no affinity. The backend seam gains
  `ThreadParams::pin_core` and `backend::CoreCount()` (ADR-0015 backend rules: seam change). The FreeRTOS backend under
  ESP-IDF pins with `xTaskCreateStaticPinnedToCore`; `Start()` returns `InvalidArgument` for a core the backend does
  not have (no silent ignore on an SMP backend). ThreadX, `none`, the host `std::thread` backend and FreeRTOS outside
  ESP-IDF ignore it. Verified: the ESP32-C6 smoke app builds in ESP-IDF v5.5.
- **`kb::rtos::SpinLock`** (ADR-0037, K6): a per-object lock for `CriticalSection{lock}`, in storage inside the object
  (no heap), nesting on one core. The seam gains `SpinInit/SpinEnter/SpinExit/SpinDestroy` and `detail::SpinStorage`.
  ESP-IDF: one `portMUX_TYPE` per lock; host: one `std::recursive_mutex`; ThreadX, `none`: the interrupt mask.
  `CriticalSection{}` keeps working on the one global lock and is documented as the older form.
- **Single-core `SpinLock` counts its own sections** (ADR-0037, K6): on ThreadX, `none` and FreeRTOS outside ESP-IDF
  a lock keeps its nesting depth in its storage, so an exit the lock never entered is ignored instead of closing
  another critical section. Tests: the FreeRTOS boundary is also built and run as a single-core, a vanilla SMP and a
  one-core pinned kernel.
- **Proof-of-life read-backs and safe-stop steps in three handlers** (ADR-0037): `kb/handlers/common/read_back.hpp`
  gives `ProvedRead` and `StopReadBack`; a value read without proof from the same transaction is `Unconfirmed`, never
  "off". tle92466ed: `ReadChannelsProved`, `DeEnergiseChannel`, `ChipOff`, `ReadCurrentProved`, and the SPI watchdog
  as an independent stop path (`ConfigureSpiWatchdog`, `ReloadWatchdog`, off by default). max22200:
  `ReadOutputsProved`, `DeEnergiseChannel`, `ChipOff`. tmc9660: `ReadFaultsProved` with a benign mask,
  `ReadCommutationMode`, `StopCoast`, `StopShortBrake`, and `ConfigureHeartbeat`, which arms the heartbeat for the
  transport in use (UART or SPI). Each stop is one bounded transaction with a read-back. Host tests cover stuck and
  all-zero lines, timeouts, the benign mask and the heartbeat per transport.
- **python-devicetree vendored** (`third_party/python-devicetree/`, ADR-0034): Zephyr v4.5.0's `dtlib` and
  `edtlib`, unmodified, with a `VENDOR.yml` of per-file SHA-256 values that a kb tool test recomputes. Apache-2.0
  and BSD-3-Clause (the ADR draft said Apache-2.0 only; corrected). Host side only, never in firmware. Added to the
  root `NOTICE`, the SOUP list, the vulnerability scan (no advisory known at the pinned commit) and the release SBOM.
- **cJSON exposure note** (`tools/vuln/scope.json`, shown on the vulnerability page): the five open cJSON advisories
  have no fixed upstream release. kb-core, the pinned drivers and the ports make no cJSON call. A product is exposed
  only if its own code, or an ESP-IDF component it enables, calls the cJSON_Utils JSON Pointer, Patch or Merge Patch
  functions or `cJSON_Compare` on untrusted input. The advisories stay open, not marked "not affected": the review
  rule keeps reachability claims out of `reviewed.json`, and kb-core cannot vouch for a product's code.
- **BSP contract gaps found by the first imported BSP** (ADR-0034, ADR-0035, drafts): `vendor.lock` gains the kind
  `source-tree` and pinning by per-file manifest (`sha256_of`, `manifest`, `covers`); `bsp.yml` gains `part`, `debug`
  and `status` (`import-baseline`, `contract`, `verified`, `released`); `KB-BSP-004` allows each vendor tool's own
  default block content, counts one finding per block, and accepts a shrink-only baseline for imported BSPs. New draft
  bindings `kb,gpio-pins` (pins of no enabled peripheral), `kb,middleware` and the include file `kb-device.yaml`
  (`kb,owner`, `kb,evidence`, `kb,dedicated-pins`); `kb,connector` numbers two-part connectors (`<part>-<n>`,
  `kb,parts`, `kb,part-stride`).
- **Devicetree and BSP decisions, drafts** (proposed, numbers provisional): ADR-0034 (devicetree is the board
  description: pinned `python-devicetree` and `dtc`, `kb dt gen|check|show`, per-domain `kb_dt_<domain>.hpp` and
  `kb_drivers.cmake`, DMA rules read from memory nodes, `KB-DT-*` checks in place of the site's bus, thread and pin
  checks; an unknown `kb,` property is an error), ADR-0035 (the BSP contract: `bsp.yml`, `vendor.lock`, variants,
  patches with a mandatory header, hooks, `kb bsp read-ioc|check|diff`, the board interface package, catalogue kinds
  `bsp`, `board`, `shield`) and ADR-0036
  (the host model with fault injection; one owner per interrupt vector; timers, DMA streams and domain channels
  claimed in the tree). Draft schemas `catalog/schemas/bsp.schema.json` and `vendor-lock.schema.json`;
  `kb-image.schema.json` gains schema 2 (board, shields, overlays, no `buses`) beside an unchanged schema 1, chosen
  by the `schema` value (the resolver still accepts schema 1 only). Two draft bindings under the new `dts/bindings/`
  (`kb,connector`, `kb,memory-region` with `kb,dma-capable`). Unit tests: `tools/kb/tests/test_bsp_schemas.py`.
  No `kb dt` or `kb bsp` code yet.
- **OpenVEX statements** (`tools/release/release_vex.py`): `kb-core-<version>.openvex.json` states, from the reviewed
  advisories of the vulnerability scan (the eight ThreadX ones today), that the pinned version of the component is
  `fixed`, with the reviewer's reason and source; the products are the SBOM's package URLs. Open advisories get no
  statement. Published in `SHA256SUMS` like the SBOM (ctest `kb_release_vex`).
- **Release SBOM with licences and package URLs** (`tools/release/release_sbom.py`): SPDX 2.3 and CycloneDX 1.6
  (`kb-core-<version>.sbom.spdx.json`, `.sbom.cdx.json`) for the 37 components of the vulnerability scan, each with its
  package URL, pinned commit and licence read from the package's own licence file (none is NOASSERTION; a missing one
  stops the build). Checked against the official schemas by `tools/release/jsonschema_lite.py` in every test run
  (ctest `kb_release_sbom`). The release workflow publishes both files in `SHA256SUMS` (so they are attested) and drops
  the thinner `kb-core-<version>.spdx.json` of `release_assets.py`; a tag whose vulnerability snapshot does not match
  its pins now fails CI.
- **Wider vulnerability scan** (`tools/vuln/scope.json`): the FreeRTOS kernel, Mbed TLS, cJSON, protobuf-c, spiffs and
  micro-ecc of ESP-IDF v5.5, the ESP32 GCC, CMake, Arm GCC and LLVM toolchains, the newest kb-core release and the ESP32
  port are scanned with the drivers, ThreadX and ESP-IDF (37 components). What is not scanned is listed in the data and
  on the page. `scan.py --check` fails when a pinned driver or ThreadX is missing from the data. The data shows five
  open cJSON advisories (see the page).
- **Weekly vulnerability scan**: `weekly-vulnerabilities.yml` calls the scan every Monday (and on demand), so the
  published vulnerability data no longer expires unnoticed. It needs ci-tools 1.28.0 (the trigger-policy exception and
  the `cache` input of the docs publish); the run uses no Actions cache and publishes only from `main`.
- `.github/dependabot.yml`: weekly grouped updates for the GitHub Actions pins (stay full SHAs) and the ESP32 example
  requirements file. Submodule pins stay manual.
- **Verify a release** (`docs/assurance/verify-release.md`): the checksums, the build provenance (`gh attestation
  verify` with `--repo kokeb-labs/kb-core` and the `ru-attest-release.yml` signer workflow), the SBOM and the OpenVEX
  file, with what each proves and what is not provided yet.

### Fixed

- **CodeQL `py/redos`** (three alerts) and `js/bad-tag-filter`: the qualifier patterns in
  `tools/lint/recursion_check.py` and the package pattern in `configurator/tools/build_catalog.py` no longer backtrack
  exponentially (same results on every input checked); the page tests match `<SCRIPT>` and `<STYLE>` in any case.
- **Release workflow**: the port SDK was named in `SHA256SUMS` but never uploaded, so the attest job failed after the
  release existed (found at v0.1.0-rc.2, repaired by hand). The release now uploads the SDK files too, and a step
  before publishing fails when `SHA256SUMS` names a file that is not uploaded.

## [0.1.0-rc.2] - 2026-11-22

The second release candidate: DMA assignment from a declared board, the rtos object-lifetime fix, the redesigned
Configurator, and the port SDK asset. `cmake/kb_version.cmake` now reads 0.1.0 (it read 0.0.0 in rc.1).
APIs may still change before 0.1.0.

### Repository

- `cmake/kb_version.cmake` is 0.1.0, so `find_package(kb 0.1 ...)` and the release tag agree.
- Test `kb_cli_unit`: the development revision is found by its kind, not as the last entry of the catalogue (the
  catalogue sorts by version, and 0.1.0 is newer than 0.1.0-rc.1).

### Added

- Port SDK ([Port SDK](docs/port-sdk.md)): every release carries `kb-port-sdk-<version>.tar.gz` (the public headers of
  the interfaces and `kb::dma`, the host models and fakes, the DMA conformance suite, the CMake helpers, the layout
  file, a slice of `catalog/compat.yml` and the licence: the `vendor` list of `tools/layout/paths.yml`) and
  `kb-port-sdk-<version>.manifest.json` (per-file SHA-256, the archive's SHA-256). Both are in `SHA256SUMS` and the
  SPDX SBOM and covered by the release's signed build provenance, so a port pins a version and a hash instead of
  keeping a copy. `tools/release/port_sdk.py` builds the archive reproducibly and verifies one; the release job
  refuses a tag whose version differs from `cmake/kb_version.cmake`; the test `kb_port_sdk` builds a minimal port from
  the extracted archive alone and runs the DMA conformance suite on it.
- Vulnerability tooling: a reviewed list (`tools/vuln/reviewed.json`, schema `kb-vex/1`) of advisories whose primary
  source names the exact pinned version as patched; the eight ThreadX advisories on `v6.5.2.202603b_rel` are on it
  (upstream GHSA `patched_versions` 6.5.2.202603b, checked 2026-11-21). The scan marks them as reviewed (`review`,
  counts `open` and `reviewed`; the schema stays `kb-vulns/1`, unreleased until now); an entry stops applying when the
  pin moves. The issue opens only for open advisories; the page and the Supply chain panel show reviewed ones as
  *fixed in the pinned version* with reason and source, and the chip reads "0 open, 8 reviewed". The OSV range error
  for these ids is noted under *Known data issues* in the configurator guide; nothing was reported upstream.
- Configurator: the *Check* panel is replaced by a *Supply chain* panel (`js/panel.js`, loaded after the first view):
  SPDX 2.3 and CycloneDX 1.6 downloads with component count, licences and pins; known vulnerabilities of the selected
  components from the scan (none known, not scanned, missing data, a warning from the 11th day); the release
  asset and its `gh attestation verify` command; tests, coverage and MISRA chips per driver (kb-core's evidence until
  drivers have their own); real blockers next to their cause, warnings and notes under a closed *Details*. The
  stylesheet now uses `light-dark()` instead of a second copy of the dark palette.

### Changed

- **Licence file**: removed the second `LICENSE` copy in `components/ports/esp32/examples/scripts` (it named "The Kokeb
  Labs Authors"); the root `LICENSE` ("The kb-core authors") covers the whole repository, and the folder's README links
  to it.
- Tests: every kb-core CTest test gets a `TIMEOUT` (`KB_TEST_TIMEOUT`, 120 s by default), and `tools/preflight.sh`
  and `tools/preflight/gates.sh` run ctest with `--timeout 300`, so a hung test fails in minutes rather than
  holding a CI runner or a workstation (a rare hang of `kb_handlers_threads` on macOS ran for 45 minutes).
- Coverage builds: the host RTOS backend and `kb_rtos_tests_host` update their profile counters atomically, as the
  threaded handler and DMA suites already do; plain counters lose counts when threads share code, and gcov then
  reports negative hits (`utils/time.hpp:131`), which fails the coverage gate.
- Configurator: while kb-core has only release candidates the page starts on the newest one (the release-candidate
  switch turns on) instead of opening with an error; *Open an existing project* is folded (now inside *Advanced*);
  on small screens a bar at the bottom shows whether the selection resolves and offers the ZIP.

- Figures: all 22 diagrams are drawn from figkit model files (`docs/model/<id>.<kind>.yml`) with the shared kinds
  (graph, state, seq, matrix, pipeline), about 640 px wide and read top to bottom so they stay readable on a phone;
  the components map still reads the repository folders, and the thread-model figure stays a module of plain figkit
  calls. The kb-core helper layer `tools/docs/kbfig.py` is removed, and `tools/docs/check_figures.py` accepts a model
  file or a module that draws with figkit ([Figures](docs/figures.md)).

### dma

- Board DMA: `board.yml` declares regions, buffers and streams; `kb image check BOARD` refuses conflicts by the rules R1
  to R15 (stream and channel use, request routing, reach, cache and MPU, interrupt priorities, GDMA budget, frame
  limits, errata, dual core, region layout) against the routing data in `tools/kb/data/dma/` and exits 1 on an error;
  `kb board gen BOARD -o DIR` writes `board_dma.hpp`, `board_dma.cpp`, `kb_dma.ld`, `board_mpu.hpp` and a report, byte
  for byte the same each time. `kb image check --selftest` runs 85 vectors (`tests/resolver/vectors/board/`, a pass and
  a fail for every rule); `tools/kb/dmadata.py --export-json` writes the data as one JSON bundle for the configurator.
  Two example boards (STM32H743, ESP32-C6), a host ctest `kb_board_gen_host` that compiles the generated code against
  `kb::dma`, and a cross-compile job that links the H7 output with `kb_dma.ld` ([Board DMA](docs/design/board-dma.md)).
- ADR-0033, DMA resources declared once (number provisional).
- Board declarations (`kb/dma/assignment.hpp`): `StreamAssignment`, `InterruptLimits`, `BusLimits` and `StreamShape`,
  the values the board generator writes from `board.yml`, with the compile-time checks `RequireInterruptTier`,
  `RequireSamePriority`, `RequireBusCarries` and `RequireShape` and four compile-fail tests.
- The pinned copy a port keeps (`tools/layout/layout.py vendor`) now includes `components/lib/dma` (headers and the
  host model with the conformance suite), so a port runs the suite against its own boundary.
- `Stream` no longer holds a 64-bit atomic: the producer's frame time is a single-writer sequence lock over two
  32-bit words, and the owner's arm time is owner-only. A firmware using `Stream` on a 32-bit Cortex-M now links
  without `__atomic_load_8` / `__atomic_store_8` (bare-metal toolchains ship no libatomic). A stall check that finds
  the producer writing on every try reports no stall.
- `Buffer` holds no address of itself: `BufferHeader` lost `Base()` and `Capacity()` (use `Buffer::Base()` and
  `Buffer::Capacity()`), and the lease carries the address it lends. An all-zero buffer is its start state, so a
  buffer may live in a `NOLOAD` section that start-up code zeroes, as the generated linker fragment places them.

### Fixed

- rtos ([ADR-0017](docs/adr/ADR-0017-native-object-lifetime.md)): every `kb::rtos` object's destructor deletes its
  native object through a new delete call per kind in the backend seam (`MutexDelete`, `RecursiveMutexDelete`,
  `SemaphoreDelete`, `QueueDelete`, `EventFlagsDelete`, `TimerDelete`). The host backend no longer builds a
  `std::mutex` or `std::condition_variable` over one that was never destroyed (the likely cause of a rare hang of
  `kb_handlers_threads` on macOS, every mutex user asleep with no holder), and a host timer's callback no longer
  runs after the timer ends. ThreadX deletes its objects (`tx_*_delete`) and frees a deleted timer's table slot;
  FreeRTOS deletes semaphores, mutexes, queues and event groups (`vQueueDelete`, `vEventGroupDelete`) and leaves
  timers, whose delete is asynchronous; `none` drops an ended timer from its clock. On the host an object still held
  or waited on by another thread is left in place rather than destroyed under it.
- ADR numbers: the asynchronous bus and held transactions record is ADR-0016 (it shared 0015 with the ThreadX
  backend); every reference follows.
- `components/lib/handlers/tests/test_threads.cpp`: a comment line over the 100-column limit.

## [0.1.0-rc.1] - 2026-11-21

The first release candidate: every part, the ESP32 and host ports and 23 pinned chip drivers, tested in CI. APIs
may still change before 0.1.0.

### Repository

- Layout ([Repository layout](docs/layout.md)): the libraries, the ports and the driver submodules sit next to each
  other under `components/` (`components/lib/`, `components/ports/`, `components/drivers/`); the JSON schemas live in
  `catalog/schemas/`. Where things live is named once, in `tools/layout/paths.yml`; CMake
  (`cmake/kb_layout.cmake`), the tools, `tools/preflight.sh` and the tests read it. `tools/layout/layout.py root`
  fails on a top-level entry outside the allowlist, and `layout.py stale` fails on a reference to a retired location.
  Consumers that keep a pinned copy of kb-core (`port-esp32`, `port-stm32`, `third_party/kb-core.lock`) get the list
  of copied files from `layout.py vendor`.
- Examples are first-class (`examples/README.md`): `examples/examples.yml` indexes them; host examples
  (`utils_checks`, `rtos_thread`, `interfaces_fakes`) are built with `KB_BUILD_EXAMPLES` and run as ctest tests
  `example_<id>` on every pull request; the documentation shows their source through snippet includes
  (`docs/parts/*.md`); the configurator catalogue carries the index (`examples`). `tools/examples/examples.py check`
  keeps all of it in step.
- Figures: every diagram is a committed light and dark SVG drawn by the Kokeb figure kit, readable at phone width;
  no Mermaid ([Figures](docs/figures.md)).

### dma

- New part `kb::dma` (`components/lib/dma/`, depends on utils): `Region` tags, `Buffer<Region, Bytes>` (static,
  line-aligned, padded), move-only `Lease` with Cpu / Device / Quarantined states, port cache hooks (`CacheOps`), the
  exactly-once `CompletionLatch`, `Stream<Frame, Frames, Region>` (copy-out ring with sequence numbers, timestamps,
  three overrun checks, signed stall check, content check, restart policy and flagged fallback), `Capabilities` and
  `DmaHealth`, compile-time frame, reach and alignment checks.
- Host model of caches and a DMA engine with injectable defects, and the conformance suite T1 to T18, each case shown
  to fail on the model with its defect; compile-fail tests, a stream fuzz target, a threaded test and a mutation
  catalogue (`tools/mutants/dma.txt`).
- ADR-0030 to ADR-0032 (numbers provisional).

### Build, CI and tools

- Test infrastructure: a dependency-free harness (`tests/harness/`), strict flags, header self-containment checks,
  compile-fail and fuzz helpers (`cmake/kb_testing.cmake`); `kb_parts_cross` for the Cortex-M build and scan.
- `tools/preflight.sh`: every CI check that runs on a workstation, plus the Linux gates and the MISRA scan in the
  CI images; `tools/lint/` holds misra_lint, eval_order_check and recursion_check.
- CI: the standalone, integration, mutation (level high, enforced), pin hygiene, layering and catalogue callers run
  on ci-tools v1.19; the MISRA scan and quality gates cover the library code (`lib/<part>/inc`, boundary files),
  not tests.
- Doxygen API reference (`_config/Doxyfile`), published under `/api/`.
- ThreadX (ADR-0015): the official kernel as the pinned submodule `third_party/threadx`; CI builds the ThreadX
  backend on it for three Cortex-M cores (`ci-cross-build.yml`) and runs its Linux-port tests in the host job; pin
  hygiene ignores `third_party/**` (ci-tools 1.21 `ignore_paths`). `tools/preflight.sh` takes `JOBS` to cap its
  builds, tests and clang-tidy, and runs the ThreadX Linux-port tests at 1000 and 100 Hz.

- Repository skeleton: layout, build settings, documentation skeleton, ADR-0001 to ADR-0005, CI caller stubs.
- Design and plan in the site (`docs/design/`), figure sources in `docs/diagrams/` embedded in the pages; every
  page in the navigation, strict build clean.
- ADR-0006: interface contracts are C++20 concepts only, with a register of permitted CRTP bases; supersedes
  ADR-0003 and records the relation to handbook ADR-0016.
- ADR-0007 and ADR-0008: MCU ports isolated in `ports/<mcu>/` as their own CMake projects; names of the kb
  repository family (`kb-port-<family>`, `kb-board-<board>`, `kb-configurator`, ...).
- ADR-0009 and ADR-0010: handler thread models declared per bus; start-up as a pipeline of declared stages,
  including bno08x and se05x.
- ADR-0011: assurance level `high` (was `safety`); drivers and handlers are not the safety layer. CI callers,
  `.kokeb/handbook.yml` and docs updated.
- ADR-0012: pins to release or rc tags only; release lock with kb-core's own SHA; pin checks PIN-011, PIN-012.
- ADR-0013: hosted configurator with repeatable downloads and evidence; skeleton page in `configurator/`.
- Install package: `kbConfig.cmake` loads component targets bottom-up, so `find_package(kb COMPONENTS interfaces)`
  and `handlers` work from an installed tree (checked with the ESP32 port's seam configure).
- Include checker rules for the port seam (LAY-010, LAY-011), no `virtual` (LAY-012) and the symbol lint.
- ADR-0014: kb-core is the assembler: its own libraries plus a catalogue and lock of pinned parts, versions
  selectable per driver, one resolver specification (`docs/design/assembler.md`) for the CLI and the site.
- ADR-0008 amended: MCU port repositories are brandless, `kokeb-labs-drivers/port-<family>` (`port-esp32`,
  `port-stm32`); code names unchanged. ADR-0001, ADR-0002, ADR-0004 and ADR-0005 accepted.
- JSON schemas in `schemas/`: catalogue, `kb-image.yml`, lock (image lock and ADR-0012 release lock).
- `kb` tool (`tools/kb/`): `kb catalog build` (offline from clones, online with `gh`), `kb resolve` (lock,
  `CMakePresets.json`, `kb_image.cmake`, a fetch script that checks every commit), `kb sbom` (CycloneDX 1.6,
  SPDX 2.3, deterministic); unit tests, a seeded property test, CTest `kb_cli_unit`.
- `configurator/resolver.mjs`: the site's resolver, the same rules; shared vectors in `tests/resolver/vectors/`
  run by both (CTest `kb_resolver_js_vectors`) plus a Python-JavaScript agreement test on mutated images.
- One project layout: `kb-fetch.sh` adds kb-core, the port and the drivers as submodules under `external/` at their
  tags (moved tags refused, `--verify` mode); `kb_image.cmake` and the presets set `KB_DRIVER_<NAME>_DIR`.
- `kb sbom` lists ESP-IDF, FreeRTOS and ThreadX as SOUP and each component's `kb:osv` scan (`--catalog`); the
  catalogue carries optional `osv`, kb-core `bindings` and driver `requires_owner`/`bindings`
  (`schemas/driver-yml.schema.json`, `kb catalog build --platforms`).
- Configurator (ADR-0013, P1 and P2 of the site): the page in `configurator/` (platform, RTOS and versions,
  searchable driver catalogue with chip figures, buses and thread models), its site checks (`CFG-*`,
  `docs/configurator-checks.md`) next to the shared rules of `resolver.mjs`, and the downloads: `kb-image.yml`, the
  lock, CMake files and `kb-fetch.sh` from the shared resolver, CycloneDX and SPDX SBOMs with SOUP and scans,
  licence and status reports, a starter project archive; `offline.html` for use from disk. Catalogue built from the
  drivers' tags (`configurator/tools/build_catalog.py`), every script pinned by SRI. User guide:
  `docs/configurator.md`.
- CI: `ci-configurator.yml` runs the site's tests, the headless browser check when Chrome is present, and the
  catalogue, SRI and offline-bundle freshness checks. The catalogue check leaves out a kb-core tag on the checked
  commit or a later one, so a release tag's own CI run passes; each kb-core release lists its handler bindings
  (the headers in `components/lib/handlers/inc/kb/handlers/bindings/` at that tag).
- Update path: `kb outdated` and `kb upgrade [--to NAME=VERSION] [--allow-rc]` plan an upgrade of a project
  from its `kb-image.yml` and lock (kb-core first, drivers gated against it, held-back versions with the gate's
  code, SemVer breaking changes, known vulnerabilities fixed and remaining) and write the new image, lock, CMake
  files, `kb-fetch.sh` and `kb-upgrade.md`; codes `KB-UPG-*`. The configurator's *Open an existing project* reads
  the files locally and shows the same plan with the same downloads (`plan` in `resolver.mjs`). Shared vectors in
  `tests/resolver/vectors/upgrade/`, Python-JavaScript agreement tests on mutated inputs, a YAML-reader parity test.
- Update path checks: a lock whose commit or kind differs from the catalogue is shown and warned
  (`KB-UPG-W04`); the site's YAML reader is linear with line caps, refuses `__proto__`, non-string keys and the
  plain forms PyYAML reads as numbers or dates; held-back versions cannot be picked and a refused pick keeps the
  table; release candidates are hidden behind a *Show release candidates* switch; "request it" and footer links to
  `kokeb-labs-drivers/driver-requests`; per-version `requires_owner` in the site catalogue and `kb` reads the
  site's `data/catalog.json` as the page does (a wrong catalogue is exit 2); the kb tool tests fail instead of
  skipping in CI without PyYAML.
- ADR-0016 (proposed): non-blocking bus access (`Start`/`Poll`, ports may adapt synchronous calls for now) and held
  bus transactions; design pages [Bus access](docs/design/bus-access.md) and
  [Fault evidence](docs/design/fault-journal.md) with their figures.

### utils

- `kb::Status` and `kb::Result<T>` (with `Result<void>`): one error model with a vendor detail code; factories in
  the value-initialise-then-set form; a default or `Failure(Ok)` result never reads as success.
- Typed time: `kb::Microseconds`, `kb::Milliseconds`, the 64-bit `kb::Instant`, saturating and round-up
  conversions, `MillisecondsToTicksCeil`, wrap-safe `ElapsedSince`/`HasElapsed`, `NarrowUs`/`NarrowMs`, `Deadline`.
- Checked, saturating and range-checked integer arithmetic (`numeric.hpp`), free of undefined behaviour.
- Constexpr table-driven CRCs with 11 catalogue presets (`crc.hpp`); byte-order loads and stores and the bounded
  `ByteReader`/`ByteWriter` (`endian.hpp`).
- `StaticVector`, `RingBuffer`, wait-free `SpscRing`; span helpers with `ConstantTimeEqual`; `FixedString` with
  number formatting and no printf.
- Unit tests, compile-fail tests, three libFuzzer targets with replayed seed corpora; ESP32-C6 smoke app.
- 100 % line and branch coverage; mutation kill rate 100 % (367 killed, 47 equivalents listed with reasons in
  `docs/assurance/equivalent-mutants.yml`); inputs go through `kb_test::Rt` so constexpr code runs at run time.
- `FaultJournal<Store, Slots>` (`fault_journal.hpp`): fault evidence that survives a reset. 32-byte records with a
  magic, a version and a CRC-32 in a ring over a `JournalStore` (`RamJournalStore<Bytes>` for host tests and RAM
  kept across a reset); torn writes detected at `Open()`, wrap-around with modulo-2^32 sequences, one bounded store
  write per `Append()`, the reset-reason record, `FindNewest(kind)`. Unit tests against a golden record and a
  libFuzzer target (`fuzz_utils_journal`) with seeds.

### rtos

- The typed API (header-only, RTOS-free): `SleepFor` (milliseconds or microseconds, at least the time asked),
  `Periodic` (fixed grid, overruns reported), `Now()`, `Mutex` with bounded `TryLockFor` and `LockGuard`,
  counting `Semaphore`, `Queue<T, N>` over internal storage, `EventFlags` (24 flags), `Timer`,
  `CriticalSection`, and the CRTP `Thread<Derived, StackBytes>` with a static stack, fixed-rate loop, stop handling
  and step statistics. Every object is constexpr-constructed and created explicitly; ISR-safe calls are the
  `...FromIsr` ones.
- Backends: `none` (deterministic fake clock, timers fire as time advances), `freertos` (two boundary files, static
  allocation only, built into the ESP-IDF component `kb`), the test-only `host` backend over std::thread in
  `components/ports/host/`.
- One contract test suite over `none` and over the FreeRTOS boundary with a fake kernel (`tests/fakes/freertos/`),
  FreeRTOS link-seam tests, multi-threaded host tests, compile-fail tests; ESP32-C6 smoke app `kb_rtos_smoke`.
- ThreadX backend (ADR-0015): `KB_RTOS=THREADX` over Eclipse ThreadX, one boundary file
  (`components/lib/rtos/backends/threadx/threadx_boundary.cpp`), static allocation only, priority-inheriting mutexes,
  the semaphore maximum, odd-sized queue items, delay-until with overrun count, nested critical sections and the stack
  high-water mark; the kernel is a product's (`KB_THREADX_INCLUDE_DIRS`) or the pinned submodule `third_party/threadx`
  (`v6.5.2.202603b_rel`, MIT, SOUP) built for `KB_THREADX_PORT`; the configure stops without one. Tested over a fake
  kernel (`tests/fakes/threadx/`, the contract suite and the seam), on the real kernel's Linux port
  (`KB_THREADX_HOST_TESTS`: the threaded suite and priority inheritance) and cross-compiled with the kernel for
  Cortex-M0+, M4F and M7F (`tools/preflight/threadx_cross.sh`, CI job ThreadX Cortex-M). Docs:
  `docs/parts/rtos-threadx.md`. The catalogue, the configurator and `kb resolve` list ThreadX as supported.
  `KB_THREADX_TICK_HZ` is the tick the kernel and the backend are built for (required with a product kernel; the backend
  fails to compile when the kernel's `TX_TIMER_TICKS_PER_SECOND` differs); `KB_THREADX_THREAD_BYTES` optionally checks
  that the backend sees the product kernel's control-block layout. kb threads never run as urgently as the ThreadX timer
  thread, and a delay-until that wakes after its grid point counts as an overrun.
- The seam and the API gain what the ThreadX backend needed and every backend now implements:
  `RecursiveMutex`/`RecursiveLockGuard`, `Thread::StartAndWaitToVerify`, `RequestPark`/`Resume`/`ResumeFromIsr`,
  `Thread::StackFreeBytes()` (FreeRTOS: the task high-water mark), `Semaphore::IsCreated()`; on a ThreadX build queue
  slots are whole kernel words (`KB_THREADX_QUEUE_WORD_BYTES`), elsewhere the item size. `Thread::Join` and
  `StartAndWaitToVerify` wait on the monotonic clock, ending within a tick of their timeout at any tick rate (`Join`
  overran by up to a tick per millisecond before). The delay-until, retake and tick-extension rules live in the
  platform-free `kb/rtos/backend_rules.hpp`.
- Fixed: the FreeRTOS backend created timers with the period in milliseconds as ticks (wrong unless the tick is
  1000 Hz); it now converts with rounding up.

### interfaces

- The contracts as C++20 concepts in `kb::iface`: `I2cBus`, `SpiDevice` (+ `SpiClockControl`), `UartPort`
  (+ `UartBaudControl`, `UartTxDrain`), `GpioOutput`, `GpioInput`, `GpioInterrupt`, `AdcChannel`, `PwmOutput`,
  `CanBus`, `MonotonicClock`, `BusyWait`, `LogSink`; vocabulary `Level`, `Edge`, `I2cFailure`, `CanFrame`,
  `LogLevel`, `Duty`.
- A type-erased `*Ref` per contract (context pointer and constant function table), each checked against its concept.
- Host port `kb::interfaces_host`: fakes of every contract with fault injection.
- Proof against the pinned drivers tmc5160, bno08x and pcal9555: thin adapters satisfy
  their port concepts over the fakes and over the `*Ref` values; compile-fail tests for misuse.
- The asynchronous contract (`async.hpp`, ADR-0016): `I2cAsync`, `SpiAsync`, `AsyncOperation`, `NonBlocking`,
  `AsyncPoll`; `AsyncFromSync<Bus, Clock>` serves it from a synchronous port with the same deadline rules. Host
  fakes `FakeAsyncI2c` and `FakeAsyncSpi` inject latency, hangs, late completions, NACKs and the cancel race.


### handlers

- Handler core (`kb/handlers/common/`): `HandlerCore<Derived, Driver, Snapshot, Command, Reply>` (CRTP) with the
  start-up pipeline runner over a declared `kStartupPlan` (sync and polled stages, deadlines from configuration,
  optional stages, `StartupReport`, retry from the first stage), the health record (Unknown, Starting, Ready,
  Degraded, Faulted, Recovering; counters, last error with the driver's code, last good time; a caller's
  `InvalidArgument` is refused, not counted), `Recover()` with backoff and an attempt limit, a published snapshot
  and a liveness beat. `EnsureInitialized()` is the one start; calls never start or recover a chip.
- `ServiceKey`: every mutating call needs it, and only the facades can make one.
- `BusDomain<Bus, ThreadModel::Owner>` (service pass with an owner check) and `BusDomain<Bus, ThreadModel::Guarded>`
  (bus mutex, statistics, bus recovery), `BusHold`; `OwnerAccess<H>` (lock-free `Latest()`, bounded request queue
  `RequestChannel`, start and recovery on the owner task) and `Guarded<H>` (handler lock then bus lock, bounded),
  with one caller API; a wrong facade, a wrong bus kind or `Guarded` over a `kRequiresOwner` chip does not compile.
- `Seqlock<T>`, `LivenessMonitor<N>`, the hook bases `I2cHooks`, `SpiHooks`, `UartHooks`, `AdcHooks`, `GpioHooks`
  and `HookTiming` (the at-least delay split, clock narrowing), and the driver-result helpers.
- One binding and handler per driver (`kb/handlers/bindings/<name>.hpp`) for all 22 pinned drivers and for se05x
  (se05x included): port over kb contracts, the error map, the
  start-up plan, the thread model and a small typed app API. One page per handler under `docs/handlers/`.
- Tests: unit tests of the core on the none backend, thread tests on the host backend (contention, timeouts,
  recovery storms), compile-fail tests, a fuzz target of the request queue, integration tests of every binding
  against the driver's own chip model in both thread models (`tests/integration/`, `KB_BUILD_INTEGRATION`), and a
  mutation catalogue of the core (`tools/mutants/handlers.txt`).
- CI: the MISRA scan covers the handler core (the bindings need the driver submodules, which the scan does not
  check out yet: they are scanned locally); coverage, lizard and the standalone matrix cover `kb::handlers`; the
  layering check compiles the integration tests; the catalogue records each binding.
  `tools/preflight/misra.sh` no longer reports a failure when the scan has no blocking finding.
- Configurator: canopen_client recorded as requiring an owner task; the catalogue shows the new driver pins.
- `BusDomain::Hold(timeout)` returns a `[[nodiscard]]`, move-only `BusHold` on both models (the bus mutex, or the
  owner pass flag, which a service pass then cannot take); `Release()`, `Bus()`, `IsOn()`, owner hold statistics.
  `BusHold` is no longer built directly. `Guarded<H>::Hold(timeout)` (`GuardedHeld`: handler then bus lock) and
  `OwnerAccess<H>::Held(hold)` (`OwnerHeld`: inline calls on the owner task) run a sequence of calls whole; the
  at25040b app calls run under either, with an integration test of a record written whole against another writer.
  Compile-fail tests: a copied hold, a discarded hold, the bus of a temporary hold, another bus's hold, a guarded
  `Held`, a blocking hot path.
- `AsyncPoller<Op, Bytes, Use>`: one asynchronous transfer per owner pass with its own buffers, never waiting;
  `AsyncUse::NonBlocking` (default) refuses a port whose Start() waits.
- Liveness: `LivenessBeat::Park()`, `Resume()`, `Parked()`; `LivenessMonitor::Verdict()` (stale and parked bits,
  `kick` only when something is watched and nothing is stale).
- `HealthJournal<Sink, N>`: the health path into the fault journal (entering Faulted, serving again, new liveness
  stalls), retried when the sink refuses.
- Tests: unit tests of each, thread tests of held calls under contention (TSan), mutation catalogue entries
  `BH-*`, `GH-*`, `OH-*`, `AP-*`, `LV-02` to `LV-04`, `HJ-*`.

### ports

- `components/ports/esp32/`: the ESP32 family port, its own CMake project and ESP-IDF component with its own deviation
  files and ESP-IDF examples. `components/ports/host/`: the host port (RTOS backend over std::thread and fakes of
  every contract) used by the tests.

### Driver pins

Submodules under `components/drivers/`, recorded in `components/drivers/drivers.lock.yml`; `catalog/compat.yml`
generated from them.

- se05x at v0.1.0-rc.2.
- At v0.1.0-rc.1: ads7952, ads9324, alicat_basis2, as5047u, at25040b, bmp581, bno08x, canopen_client, dynamixel,
  fdo2, isf15acp4, max22200, mcp9700, ntc_thermistor, pca9685, pcal9555, pf1550, sfm_flow_meter, tle92466ed,
  tmc5160, tmc9660 and ws2812_rmt.

[Unreleased]: https://github.com/kokeb-labs/kb-core/compare/v0.1.0-rc.4...HEAD
[0.1.0-rc.4]: https://github.com/kokeb-labs/kb-core/releases/tag/v0.1.0-rc.4
[0.1.0-rc.3]: https://github.com/kokeb-labs/kb-core/releases/tag/v0.1.0-rc.3
[0.1.0-rc.2]: https://github.com/kokeb-labs/kb-core/releases/tag/v0.1.0-rc.2
[0.1.0-rc.1]: https://github.com/kokeb-labs/kb-core/releases/tag/v0.1.0-rc.1
