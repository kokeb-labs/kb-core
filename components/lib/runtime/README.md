# kb::runtime

**Status: experimental** ([ADR-0037](../../../docs/adr/ADR-0037-product-hal-runtime.md), accepted provisional until
Nefas stage C runs on hardware). The API may change in any release candidate without a deprecation period. Pin an
exact kb-core tag. Leaving experimental: see [Experimental parts](../../../docs/versioning.md#experimental-parts).

The machinery a product HAL runs between its managers and `kb::handlers` ([ADR-0037](../../../docs/adr/ADR-0037-product-hal-runtime.md)):
plain-data snapshot cells that work inside one image and across two, request rings for exactly-once commands, the
SafeLine stop path, authority, the part table checks, the start runner, the presence hub and the safe worker. Used
only by the HAL.

## Where it sits

```text
kb::utils  <-  kb::rtos  <-  kb::interfaces  <-  kb::handlers  <-  kb::runtime
   ^                                                                  |
   |  Reading, Quality, Outcome, Completion, Presence, PartSet,      |
   +--- the vocabulary applications see (namespace kb) ---------------+
```

- `kb::runtime` depends on all four parts below it (`kb_add_part(runtime DEPENDS handlers interfaces rtos utils)`)
  and nothing below depends on it. It reuses what is there: `SnapshotValue` and `kReadAttempts` (handlers),
  `HealthRecord` and `HealthState` (handlers), and the handler start pipeline, which a HAL's `PartTargets` calls.
- What an application sees of it is not here: `kb::Reading`, `kb::Outcome`, `kb::Completion`, `kb::Presence` and
  `kb::PartSet` are in `kb::utils` (`kb/utils/reading.hpp`, `outcome.hpp`, `presence.hpp`), so an application never
  includes `kb/runtime/...` (ADR-0001). The runtime produces these values; the HAL hands them to the application.

## Rules

- Header-only (`inc/kb/runtime/*.hpp`); no boundary file, no SDK header, no `#if` on a platform macro.
- No heap, exceptions, RTTI or virtual functions; capacities are template parameters, tables are `constexpr`,
  dispatch is static (a HAL implements `PartTargets` and `SafeTargets` with a `switch`), and no `void*` appears here.
- Every cell is a plain struct of `SharedWord`s (standard layout, trivially default constructible, implicit lifetime,
  no pointer), accessed only through `std::atomic_ref<uint32_t>`. Each word has one writer; no read-modify-write
  crosses a core.
- Builds on every core, Armv6-M included: words are 32-bit loads and stores (one instruction anywhere), and
  `Authority` uses the `kb::utils` read-modify-write helpers, which mask interrupts on cores without the instructions
  (ADR-0039).
- Nothing here names a core, a product or a part: the HAL's tables and enums do.

## Hot paths

Everything on a real-time path is bound at compile time: a cell publish or read, a safe-worker step and a
start-runner step are inline templates over the HAL's own types, with no virtual call, no pointer to a function and
no type erasure. Cells copy small trivially-copyable structs (at most `kMaxCellBytes`, 1024 bytes); large data stays
in its owner and is asked for through a request. No lock is taken anywhere in this part. Each header states its
per-call cost in its file comment.

## Channels

| Header | What it gives |
| --- | --- |
| `snapshot_cell.hpp` | `SharedWord`, `Load`/`Store`, `WrapDiff`, `ToWords`/`FromWords` (from `kb/utils/words.hpp`: bit_cast and shifts, one chip, one byte order), `CellValue` (padding-free, compiler-checked); `SnapshotCell<T>` (`Publish`, `TryRead`, `Read`: `Busy` after `kReadAttempts` torn copies, `NotReady` before the first publish); `SnapshotReader<T>` and `FreshnessPolicy` |
| `command_cell.hpp` | `Command<T>`, `CommandCell<T>`, `CommandSender<T>`, `CommandReceiver<T>`, `CommandAck`: a latest-wins command with an acknowledgement in the receiver's own observation (ADR-0041 point 5) |
| `reading_cell.hpp` | `ReadingCell<T>`, `ToCell`, `FromCell`: a producer's `kb::Reading<T>` (quality reason, `sample_seq`, 64-bit time) as padding-free words through a `SnapshotCell`; the reader's freshness and the producer's reason merge on the far side (ADR-0041 point 3) |
| `region.hpp` | `RegionHeader`, `PublishRegionHeader`, `CheckRegionHeader` (the layout fingerprint that fills its version word is a CMake module, below) |

- `CommandCell<T>` (a `SnapshotCell` of `Command<T>` = sequence, epoch, payload; 8 bytes over `sizeof(T)`; T and
  `Command<T>` must be `CellValue`s) carries a command from one context to another. The sender calls
  `Attach(epoch, ack)` once per start: the epoch is moved up until it differs from the epoch in the cell and in the
  receiver's latest `ack`, and the one used is returned; the sequence starts at 1. The epoch source must survive the
  sender's cold boot or be unique per boot (a retained or backup-domain counter, or a boot-time TRNG word), supplied by
  the HAL that composes the images; if the cell and the ack are both wiped and the epoch repeats, the first command
  that equals the receiver's remembered one is not applied and its ticket reads `Pending`, never `Done`.
  `Submit(v)` publishes the command and returns `Pending{seq}` (`Refused(NotReady)` before `Attach`; a command still
  waiting is replaced). The receiver's `Take(out, ack)` returns each new command once (sequence or epoch differs) and
  fills `ack.applied_seq` and `ack.epoch`; after applying it the receiver calls `ack.Complete(status)` and puts the
  `CommandAck` in its own observation cell (an ack not yet completed reads `Pending`). `Poll(ticket, ack)`: another
  epoch is `Pending`; `applied_seq == ticket` and `applied` is `Done(ack.status)`; an `applied_seq` after the ticket
  (wrap-aware) is `Lost(Busy)` because a superseded command's effect cannot be proved (Q45); otherwise `Pending`.
  Sequence 0 means "none" and is skipped on wrap. The receiver's `Attach()` skips the command waiting now (its
  sender stays `Pending` until its own deadline). An authority epoch is a field of `T`.

- `ReadingCell<T>` (T a `CellValue` of whole words) adds 16 bytes. The merge of the reader's verdict and the
  producer's reason: `NotYet` and `Failed` from the reader win; `Stale` with an `Ok` producer is `Stale`; a `Stale`
  or `Ok` reader takes a producer reason that is not `Ok`; `Ok` with `Ok` is `Ok`; a quality word outside
  `kb::Quality` reads `Failed`. `sample_seq` and `sampled_at_us` stay the producer's.
- A cell is zeroed, never constructed: a static object in one image, or a member of the shared-region struct.
- One writer per cell. A `SnapshotReader` holds the cell as `const`, keeps its own last good copy, and gives a
  `kb::Reading<T>` (a reference to its own copy) whose quality comes from the age of that copy, counted from when
  the reader took it, on the reader's own clock: `NotYet` before the first copy, `Stale` for a first copy until a
  second publish shows the writer alive, then `Ok`, `Stale` and `Failed`. A stopped writer (even one stopped
  mid-write) and a cell that only ever reads torn age; a writer that republishes an unchanged value stays fresh.
- A writer that restarts after stopping mid-write continues from the next odd sequence value, so no reader mistakes
  the half-written value for a finished one. The publish count skips 0 when it wraps, so a published value never
  reads `NotReady`.
- The region owner zeroes the region and calls `PublishRegionHeader` with its magic, version and `sizeof` of the
  region; the other image calls `CheckRegionHeader` (`NotReady`, `NoDevice`, `Unsupported`, `CrcMismatch`) before it
  touches any channel. A field moved inside the same size is not caught by the size check; the layout fingerprint
  below is the second guard.

### Layout fingerprint (ADR-0041 point 1)

`cmake/kb_layout_fingerprint.cmake` (installed with the package) replaces the manual version bump. The HAL names the
header that defines its shared-region struct; both images are built from one tree, so both get the same constant.

```cmake
find_package(kb CONFIG REQUIRED COMPONENTS runtime)   # defines kb_layout_fingerprint(); in kb-core's tree: include(cmake/kb_layout_fingerprint.cmake)
kb_layout_fingerprint(TARGET hal_region ROOT compose/region.hpp)    # after the target's include directories are set
```

```cpp
#include "kb_layout_fingerprint.hpp"    // <build>/kb_layout_fingerprint_hal_region/, added to the target
kb::runtime::PublishRegionHeader(region.header, kMagic, kb::generated::kLayoutFingerprint, sizeof(Region));
```

CMake follows every quoted `#include "..."` from `ROOT` (the including file's directory first, then the include
directories of the target and of the targets it links), hashes the sorted relative paths and contents of that closure
with SHA-256 and writes the first 32 bits as `kb::generated::kLayoutFingerprint`. An unresolved quoted include is a
configure error; angle-bracket includes are not followed; a cycle ends. The scan is textual, so a comment edit (or a
commented-out include) in the closure changes the value: both images are rebuilt anyway. It costs nothing at run time
and a few milliseconds at configure. Tested by `ctest -R kb_layout_fingerprint` (`tests/cmake/`).

## Rings, the safe line and authority

| Header | What it gives |
| --- | --- |
| `request_ring.hpp` | `RingCell<Req, Reply, N>`, `RingProducer` (`Attach`, `Post`, `Poll`), `RingConsumer` (`Attach`, `Drain`) |
| `safe_line.hpp` | `SafeLineCell<R>`, `SafeLine<R, Self>` (`Trip`), `SafeTripWatch`, `SafeProgress`, `SafeState`, `SafeStateOf`, `CombineSafe` |
| `authority.hpp` | `Authority` (`Revoke`, `Hold`, `Release`, `Grant`, `Valid`, `Granted`, `Held`, `Epoch`): same image only |

- Rings are for exactly-once commands only; a setpoint or an intent is a latest-wins `SnapshotCell`.
- `Post()` answers `Pending{id}` or `Refused` (`NotReady`, `Busy`, `Full`). A request runs from a copy, after `tail`
  moved; its record carries the id twice. `Poll()` reads only and answers `Pending`, `Done` or `Lost`; the caller's
  deadline is the caller's own. A slot is posted again only once the request N posts back completed.
- One producer context per ring: two live producers on one ring are a composition error the ring cannot detect, so
  each producer context gets its own ring and the endpoints cannot be copied. A restart of the producer context
  (its new run's `Attach()`) cuts off what the old run left queued. An owner restart skips the queue; those tickets
  read `Lost`. A record already written before the restart still reads `Done`.
- A trip is a per-requester counter: never full, never refused, never behind a command. The requester index is a
  template argument, checked at compile time. `Trip()` returns `Pending{round}`; each owner context publishes its
  `SafeProgress`, and the presence hub combines them into `Working`, `Safe` or `Unconfirmed`.
- `Authority` has many writers (`Revoke` from anywhere), so it is a `std::atomic` object, not a cell. `Grant` takes
  the epoch the owner saw, so a grant can never undo a revoke it did not see; a stale epoch or a hold is
  `Refused(NotPermitted)`. Each owner context has one, held by its `SafeWorker` while a trip is not covered.

## Parts and start

| Header | What it gives |
| --- | --- |
| `part_table.hpp` | `PartSpec`, `PartKind`, `ContextSpec`, the `PartTable` concept, `CheckedTable`/`IsValid` (one message per broken rule), `ProbeStep`, the `PartTargets` concept, `PresenceFromHealth`, `PresenceFromFailure` |
| `start_runner.hpp` | `StartRunner<T, Ctx>` (`NotFitted`, `Blocked`, `Probing`, `Serving`, `Backoff`), `PartRow` (eight bytes, no padding), `ContextStatus<T>` |
| `presence_hub.hpp` | `PresenceHub<T, Domain>` (`Refresh`, `Entry`, `Presences`, `Missing`, `SafeStatus`, `PeerSafeStatus`, `SafeRow`, `PeerSafeRow`, `PeerFreshness`, `ContextFreshness`, `Readiness`, `Status`), `DomainStatus<T>`, `SafeRound`, `Freshness`, `ReadyState` |

- One part per chip by default. Only a `fatal` part stops a start; the entry code checks it once and the runner
  never probes it. Every other part starts, fails, backs off (doubling to its ceiling) and is probed again for ever.
- Each entry to `Probing` calls `BeginProbe()`, so no attempt answers from an earlier one. One `Probe()` call per
  step, round-robin; an attempt's budget ends it even when every step answered `Busy`. The budget is the part's own
  effort: each call costs one step period of the owner context (`period_us`, required), so parts that probe at the
  same time share turns and each keeps its whole budget. A failed probe that reports `Ok` shows `Faulted`. With K
  parts probing, a part's turns are K steps apart, so wall-clock timeouts inside a handler's own start plan stretch
  by the number of parts probing.
- One status cell per owner context (`ContextStatus`: its parts and its stop progress) and one per domain
  (`DomainStatus`, published by the safety context: every part, and per requester the round every owner context
  covered and its state, read by peers through `PeerSafeStatus`). A context or peer that stops publishing reads
  `Probing` with cause `Timeout`, never its last good presence; a hub that starts after a peer stopped shows the
  peer's last copy as late until it reads silent, at most `fail_after_us` later.
- `PeerFreshness` and `ContextFreshness` say how long a peer domain or owner context has been silent (`age_us` since its
  sequence last moved, as of the last `Refresh`) with the hub policy's verdict, so a backstop with its own window needs
  no second reader on the same cell.
- A part is a `Plant` (the default) or a `Feature` (`PartSpec::kind`; `PartSpec` grows from 20 to 24 bytes, in
  flash). `Readiness()` sums up the fitted plant parts of the hub's domain: `Starting` while one is `Probing` or `Blocked`, `Ready` when all are
  `Ok`, `Degraded` otherwise (O(parts), for the application, not for every step). A feature never changes it, and
  whether the start failed stays the entry code's answer (fatal parts are checked once). Two table rules guard it,
  each a compile error: a fatal part is a `Plant`, and a `Plant` part does not depend on a `Feature` (a missing
  feature must not hide a plant part behind `Blocked`). `Readiness()` stays `Starting` while a plant part is `Blocked`
  or its owner is silent, even if another plant part has already failed; whether a failed state should win over
  `Starting` is an open owner decision.
- A part value outside the table reads `NotFitted` (with `InvalidArgument` from the hub), never another row.

## Safe stop

| Header | What it gives |
| --- | --- |
| `stop_line.hpp` | the `StopLine` concept, `CutAll` (register-level lines only, checked at compile time) |
| `safe_worker.hpp` | `SafeWorker<R, N, P>`, `ReleasePolicy`, `SafeStep`, `TargetState`, the `SafeTargets` concept |

- Stage 1: the requester cuts its register-level lines with `CutAll()` and revokes the owner contexts' `Authority`,
  then trips the SafeLine. Stage 2: each owner context calls `SafeWorker::Step()` first in its step, one bus
  transaction per step, round-robin over its targets. On a new trip the step first holds the context's `Authority`
  (revoked, grants refused until a round covered every trip it saw), so a trip from another image takes the drive
  too, at the owner's next step. After a release the worker looks again: a trip during the round's last `StopStep()`
  holds the `Authority` at once. One `Authority` per `SafeWorker`: the hold is one bit, not a count, so workers must
  not share one. A target that stays `Pending` keeps the `Authority` held until it is confirmed or the system
  restarts. A service image (`ReleasePolicy::OperatorInService`) may also call `OperatorRelease(now)`: refused
  (`NotPermitted`) unless a round is open and overdue, otherwise every `Pending` target becomes `Unconfirmed` (never
  `Safe`), the hold ends and `SafeProgress::operator_releases` counts it; the HAL writes the fault-journal entry. A
  ship image (the default `RestartOnly`) cannot call it: it does not compile (ADR-0041, Q46; experimental).
- A requester in the other image sees where a late stop is stuck (ADR-0041, G4 and G5; experimental):
  `SafeProgress` carries `first_target` (open round: the first `Pending` target; finished: the first `Unconfirmed`;
  `kNone` = 0xFF otherwise) and `worker` (1 when a `SafeWorker` wrote it). `SafeRound` carries `overdue`,
  `first_context` and `first_target`: the lowest owner context that holds the round back (silent, no worker mark,
  or working) or left a target unconfirmed. A context with no worker mark is late at once, so a forgotten
  `SafeWorker` shows on the first look; `ExpectEveryOwnerContextHasWorker(hub)` checks a composition in a host test.
  A context has at most 254 targets and a domain at most 254 contexts, so an index fits a byte.
- A trip during an open round is covered by the next round, which opens when the open one closes; the open round is
  never restarted, so a requester that trips every step cannot starve the targets.
- A target is `Confirmed` only with a read-back that proves it (`proven`); safe without proof is `Unconfirmed`. A
  failing target is worked again every step; past the deadline (counted from the first trip the round covers) the
  round is `overdue` and still worked, and a new trip never clears the flag.
- Whether a read-back is a proof is the handler binding's call. When `kb::handlers::ReadBackProof` lands, a binding
  sets `proven = (proof != ReadBackProof::None)`; the runtime keeps a plain `bool`.

## Tests

`tests/` (see [tests/README.md](tests/README.md)): unit tests per area, `std::thread` stress tests for the shared
pieces, a regression test per review finding, and compile-fail tests for the compile-time rules.

## API listings

Moved from [ADR-0037](../../../docs/adr/ADR-0037-product-hal-runtime.md) on 2026-12-05 (the record states the
decisions; the code is the authority, these are the shapes the record was written against).

### 3. Vocabulary (`kb/utils/reading.hpp`, `outcome.hpp`, `presence.hpp`, `type_erasure.hpp`)

```cpp
namespace kb {

enum class Quality : uint8_t { NotYet, Ok, Stale, Failed, OutOfRange, NotFitted };

/// A value with why it may be used. sample_seq moves with every new sample (a failed one included) and never on a
/// re-publish; sampled_at_us is the producer domain's clock and is never re-stamped.
template <typename T>
struct Reading {
  T value{};
  Quality quality{Quality::NotYet};
  uint32_t sample_seq{0U};
  uint64_t sampled_at_us{0U};
  [[nodiscard]] constexpr bool IsOk() const noexcept;
};

/// What a mutator did. Done: the effect happened in this call. Pending{ticket}: not done yet; each mutator's
/// documentation says where to confirm it (an observation's applied_seq >= ticket, a ring Poll, a stop round).
/// Refused{status}: nothing was done.
enum class OutcomeKind : uint8_t { Done, Pending, Refused };
class Outcome;  // Done(status), Pending(ticket), Refused(status); Kind(), Code(), Ticket(), IsDoneOk()

enum class CompletionState : uint8_t { Pending, Done, Lost };
struct Completion { CompletionState state; kb::Status status; uint32_t detail; };

enum class Presence : uint8_t { NotFitted, Probing, Ok, Degraded, Absent, Faulted, Blocked };
[[nodiscard]] constexpr bool IsUsable(Presence p) noexcept;  // Ok or Degraded

template <typename Part>
struct PresenceEntry { Part part; Presence presence; kb::Status cause; uint32_t detail; Part root; };

template <typename Part, std::size_t N>
class PartSet;               ///< a bitset sized by the HAL's part count

namespace detail {
template <typename T> [[nodiscard]] T& ContextAs(void* self) noexcept;              // DEV-KBC-004
template <typename T> [[nodiscard]] const T& ContextAs(const void* self) noexcept;  // DEV-KBC-004
}  // namespace detail
}  // namespace kb
```

### 4. Parts, plan and presence (`part_table.hpp`, `start_runner.hpp`, `presence_hub.hpp`)

```cpp
namespace kb::runtime {

enum class PartKind : uint8_t { Plant, Feature };
enum class ReadyState : uint8_t { Starting, Ready, Degraded };

template <typename Part, typename Context>
struct PartSpec { Part part; Context owner; bool fatal; std::array<Part, kMaxDeps> deps; uint8_t dep_count;
                  uint32_t budget_ms; uint32_t backoff_ms; uint32_t backoff_max_ms;
                  PartKind kind; };  // Plant (default) or Feature
template <typename Context, typename Domain>
struct ContextSpec { Context context; Domain domain; bool safety; int8_t core; uint32_t priority;
                     uint32_t period_us; };

/// What a HAL's table type provides (all constexpr): Part, Context and Domain enums (dense from 0),
/// kRequesters (SafeLine requesters per domain), kParts and kContexts.
template <typename T> concept PartTable;

/// Each broken rule is a compile error naming it: each part and context once, in enum order; dependencies listed
/// earlier and owned in the same domain; fatal parts depend only on fatal parts and are plant parts; a plant part does
/// not depend on a feature part; the safety context owns only fatal parts (it owns no bus).
template <PartTable T> [[nodiscard]] consteval bool IsValid() noexcept;

/// What the runner calls on the HAL's parts (static dispatch; the HAL implements it with a switch, no void*).
template <typename X, typename Part>
concept PartTargets = requires(X& x, const X& cx, Part p, kb::Instant now) {
  { x.BeginProbe(p) } noexcept;                              // normally the handler's restart
  { x.Probe(p, now) } noexcept -> std::same_as<ProbeStep>;   // at most one bus transaction
  { cx.Live(p) } noexcept -> std::same_as<Presence>;         // a serving part, no I/O
  { cx.Fitted(p) } noexcept -> std::same_as<bool>;           // from the board description only
};

/// One per owner context, for that context's parts. States: NotFitted, Blocked, Probing, Serving, Backoff.
template <PartTable T, typename T::Context Ctx>
class StartRunner {
 public:
  void Step(kb::Instant now, const std::array<Presence, N>& presence, Targets& targets) noexcept;
  [[nodiscard]] std::array<PartRow, N> Rows() const noexcept;  // into the context's ContextStatus cell
};

/// Runs in the safety context and only reads: the ContextStatus cells of its owner contexts and the DomainStatus
/// cells of its peers. Derives the root of every Blocked part; a silent context or peer makes its parts read
/// Probing with cause Timeout; answers Missing(required) and the state of a stop round.
template <PartTable T, typename T::Domain Self>
class PresenceHub {
 public:
  void Refresh(kb::Instant now) noexcept;
  [[nodiscard]] PresenceEntry<Part> Entry(Part p) const noexcept;
  [[nodiscard]] PartSet<Part, N> Missing(const PartSet<Part, N>& required) const noexcept;
  [[nodiscard]] SafeState SafeStatus(std::size_t requester, uint32_t round) const noexcept;
  [[nodiscard]] SafeState PeerSafeStatus(Domain d, std::size_t requester, uint32_t round) const noexcept;
  [[nodiscard]] SafeRound SafeRow(std::size_t requester) const noexcept;  // covered, state, overdue, first context and target
  [[nodiscard]] SafeRound PeerSafeRow(Domain d, std::size_t requester) const noexcept;
  [[nodiscard]] Freshness PeerFreshness(Domain d) const noexcept;       // {quality, age_us}, as of the last Refresh
  [[nodiscard]] Freshness ContextFreshness(Context c) const noexcept;   // kNoAge when never heard; Failed outside the table
  [[nodiscard]] ReadyState Readiness() const noexcept;   // Starting / Ready / Degraded, fitted plant parts only
  [[nodiscard]] DomainStatus<T> Status() const noexcept;  // published only on a clean liveness verdict
};
/// {parts[N] (PartRow: presence, cause, root row, detail), safe[R] (SafeRound: covered round, state, overdue, first context, first target)}; padding-free.
template <PartTable T> struct DomainStatus;

[[nodiscard]] constexpr Presence PresenceFromHealth(const kb::handlers::HealthRecord& record) noexcept;
[[nodiscard]] constexpr Presence PresenceFromFailure(kb::Status status) noexcept;  // NoDevice, CrcMismatch,
                                                                                    // Timeout -> Absent
}  // namespace kb::runtime
```

### 5. Channels (`snapshot_cell.hpp`, `command_cell.hpp`, `reading_cell.hpp`, `region.hpp`, `request_ring.hpp`)

```cpp
namespace kb::runtime {

static_assert(std::atomic_ref<uint32_t>::is_always_lock_free);

/// Latest value, one writer. The Seqlock algorithm of kb::handlers over plain words; T at most kMaxCellBytes.
template <CellValue T> struct SnapshotCell {
  void Publish(const T& v) noexcept;
  [[nodiscard]] kb::Result<T> Read() const noexcept;   // Busy when torn, NotReady before the first publish
};
/// One per reader: keeps the last good copy and ages it from when it took it, on its own clock.
template <CellValue T> class SnapshotReader {
 public:
  explicit SnapshotReader(const SnapshotCell<T>& cell) noexcept;
  /// NotYet, Ok, Stale or Failed; the reading lives in the reader until its next Read().
  [[nodiscard]] const kb::Reading<T>& Read(kb::Instant now, const FreshnessPolicy& policy) noexcept;
};

/// Latest-wins command, one sender, one receiver; the ack is a field of the receiver's observation (ADR-0041 point 5).
template <CommandValue T> using CommandCell = SnapshotCell<Command<T>>;   // Command<T> = {uint32_t seq; uint32_t epoch; T payload;}
struct CommandAck { uint32_t applied_seq; uint32_t epoch; kb::Status status; uint8_t applied; std::array<uint8_t, 2> reserved; void Complete(kb::Status s) noexcept; };
template <CommandValue T> class CommandSender {                           // not copyable
 public:
  uint32_t Attach(uint32_t epoch, const CommandAck& ack, uint32_t first_seq = 1U) noexcept;  // returns the epoch used
  [[nodiscard]] kb::Outcome Submit(const T& v) noexcept;                  // Pending{seq}; Refused(NotReady) before Attach
  [[nodiscard]] kb::Completion Poll(uint32_t ticket, const CommandAck& ack) const noexcept;  // Done / Lost(Busy) / Pending
};
template <CommandValue T> class CommandReceiver {                         // not copyable
 public:
  void Attach() noexcept;                                                 // skips the command the cell holds now
  [[nodiscard]] bool Take(T& out, CommandAck& ack) noexcept;              // true for a new, clean command; ack = {seq, epoch}
};
/// A kb::Reading<T> as padding-free words (T: a CellValue of whole words). 16 bytes over sizeof(T).
template <ReadingCellValue T> struct ReadingCell { T value; uint32_t quality; uint32_t sample_seq; uint32_t at_lo; uint32_t at_hi; };
template <ReadingCellValue T> [[nodiscard]] constexpr ReadingCell<T> ToCell(const kb::Reading<T>& r) noexcept;
/// seen = a SnapshotReader's reading of the cell (the reader's freshness in `quality`); the result merges it with
/// the producer's reason. sample_seq and sampled_at_us are the producer's.
template <ReadingCellValue T> [[nodiscard]] constexpr kb::Reading<T> FromCell(const kb::Reading<ReadingCell<T>>& seen) noexcept;

/// Commands that run exactly once: one producer context, one owner context, N slots and N completion records.
template <CellValue Req, CellValue Reply, std::size_t N> struct RingCell;
template <CellValue Req, CellValue Reply, std::size_t N>
class RingProducer {
 public:
  [[nodiscard]] kb::Outcome Post(const Req& r) noexcept;                   // Pending{id} or Refused
  [[nodiscard]] kb::Completion Poll(uint32_t id, Reply* reply = nullptr) const noexcept;  // reads only
};
template <CellValue Req, CellValue Reply, std::size_t N>
class RingConsumer {
 public:
  /// Copies each request out, advances tail, runs handler(copy) -> kb::Result<Reply>, writes the record
  /// (id_begin, body, id_end last). Never holds a pointer into the ring across the handler.
  template <typename Handler> std::size_t Drain(Handler&& handler, std::size_t max) noexcept;
};

/// Checked at start before any channel is touched: NotReady, NoDevice (magic), Unsupported (version),
/// CrcMismatch (size_bytes, the sizeof the region as the owner was built).
struct RegionHeader { SharedWord magic; SharedWord version; SharedWord size_bytes; SharedWord ready; };
}  // namespace kb::runtime
```

### 6. The safe stop (`safe_line.hpp`, `authority.hpp`, `stop_line.hpp`, `safe_worker.hpp`)

```cpp
namespace kb::runtime {

/// A line whose de-assertion removes energy. kRegisterLevel: Cut() is register writes only, callable from any
/// context and from an interrupt handler (stage 1). Otherwise it is a stage-2 target of its bus owner.
template <typename L>
concept StopLine = requires(L& l, const L& cl) {
  { L::kRegisterLevel } -> std::convertible_to<bool>;
  { l.Cut() } noexcept;
  { cl.ReadBack() } noexcept -> std::same_as<kb::Result<bool>>;  // true = at the safe level (pad read)
};
template <StopLine... Lines> void CutAll(Lines&... lines) noexcept;  // register-level lines only (static_assert)

/// Energise or drive permission of one owner context, same image. Revoke() from anywhere; Hold() and Release()
/// by that context's SafeWorker only; Grant() only by the owner context on an explicit request that names the
/// epoch it saw revoked, so a grant never undoes a revoke it did not see, and never while held.
class Authority {
 public:
  void Revoke() noexcept;
  void Hold() noexcept;      // revoke, and refuse every grant until Release()
  void Release() noexcept;
  [[nodiscard]] kb::Outcome Grant(uint32_t expected_epoch) noexcept;  // Done, Refused(NotPermitted),
  [[nodiscard]] bool Valid(uint32_t epoch) const noexcept;            // Refused(AlreadyStarted)
  [[nodiscard]] bool Held() const noexcept;
  [[nodiscard]] uint32_t Epoch() const noexcept;
};

/// Per domain: one requested[] word per requester, its own. The requester index is a template argument.
template <std::size_t R> struct SafeLineCell;
template <std::size_t R, std::size_t Self>
class SafeLine {
 public:
  [[nodiscard]] kb::Outcome Trip() noexcept;  // Pending{round}; never refused, never queued
};

enum class TargetState : uint8_t { Pending, Confirmed, VacuousSafe, Unconfirmed };
struct SafeStep { bool done; bool safe; bool proven; kb::Status status; };  // one bus transaction

/// Per owner context; Step() first in every owner step. Holds the context's Authority while a trip is uncovered.
enum class ReleasePolicy : uint8_t { RestartOnly, OperatorInService };
template <std::size_t R, std::size_t N, ReleasePolicy P = ReleasePolicy::RestartOnly>
class SafeWorker {
 public:
  SafeWorker(const SafeLineCell<R>& cell, Authority& authority, uint32_t deadline_ms) noexcept;
  template <SafeTargets X> void Step(kb::Instant now, X& targets) noexcept;
  [[nodiscard]] const SafeProgress<R>& Progress() const noexcept;  // {covered[R], unconfirmed, working, overdue,
                                                                    //  first_target, worker, operator_releases}
  [[nodiscard]] kb::Outcome OperatorRelease(kb::Instant now) noexcept;  // only for OperatorInService
};
}  // namespace kb::runtime
```
