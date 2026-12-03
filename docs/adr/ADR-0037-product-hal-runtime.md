# ADR-0037: The product-HAL runtime: vocabulary, owner contexts, channels and the safe stop

Status: Proposed (draft, 2026-12-03). The number is provisional until the record is merged (highest record today:
ADR-0036). Amends ADR-0001 (a fifth library part), ADR-0034 point 5 (stop-critical properties), ADR-0036 point 6
(same-image domain channels) and the deviation DEV-KBC-004 (its location). The design record is kept outside kb-core.

## Context

Three product HALs are being written on kb-core: one on a two-image dual-core part (two cores, separate RAM views,
shared memory between them), one on a dual-core SMP part (one image, two cores), one on a single-core part. They
need the same machinery between their managers and kb-core's handlers, and the first HAL skeleton wrote it locally.
An independent review of that skeleton found three blockers and eleven major defects, most of them in this
machinery rather than in product code:

| Finding | Defect |
| --- | --- |
| B1 | A safe-stop request shared one 8-slot FIFO with ordinary intents and could be refused `Busy` forever |
| B2 | The mailbox could report a request done that never ran: a slot pointer was held across the handler while a timed-out poll freed and a new post reused the slot; two producers on one mailbox |
| B3 | A part that failed after it started was never probed again; a re-probe returned a cached Ok without any bus call |
| M2-M5 | Nothing kept a drive stopped after a safe stop; an emergency stop had no visible completion; a stuck-at-zero read-back "confirmed" a de-energised output; a failed or late second stage was never retried |
| M6, M7 | Multi-chip writes ran in the caller's thread; several threads wrote one manager's state; readers bypassed the seqlocks; a reader invented a sequence number |
| M8 | Re-publishing a stale value bumped its sequence and time, so a frozen value looked fresh forever |
| M9 | Cross-core pieces used C++ objects and function pointers that only work inside one image |
| M10 | Core names and the product's part list were hard-wired into the runner, the presence hub and the plan check |
| M11 | The type-erasure helper was copied from `kb/interfaces/refs.hpp` without its deviation, because applications may not include `kb::interfaces` |

The second and third HAL studies need the same pieces with the same shape: a reading with a quality reason, an
outcome that never claims an effect the caller did not cause, a presence per part with a root cause, a start plan as
data in which only platform parts are fatal, lock-free snapshots between threads and cores, commands with
completions, and a two-stage safe stop. kb-core already has the single-image building blocks (`Seqlock`,
`RequestChannel`, `OwnerAccess`, `HealthTracker`, `LivenessMonitor`, ADR-0009, ADR-0010) but nothing a product HAL
can use across images, nothing that knows about parts, and no safe-stop machinery. The owner's rule is that
generic mechanism two products really share moves into kb-core by ADR; shared code with domain meaning (a valve
bank, an axis) may live in a separate shared library instead, never as a base-class kit.

## Decision

### 1. Two homes

| What | Part | Namespace | Who may include it |
| --- | --- | --- | --- |
| Vocabulary the application sees | `kb::utils` (existing part) | `kb` | everyone |
| Machinery the HAL runs | `kb::runtime` (new part, `components/lib/runtime/`) | `kb::runtime` | the HAL only |

Layering becomes `utils <- rtos <- interfaces <- handlers <- runtime` (amends ADR-0001). `kb::runtime` depends on
all four parts below it; nothing below depends on it. It is header-only like the other parts (`inc/kb/runtime/`,
`src/*.ipp`), has no boundary file, and builds alone with its declared parts (`tests/standalone/`).

Two small contracts are added to `kb::interfaces` (ADR-0006 concepts, each with a `*Ref` and a host fake), because
every product HAL needs them and every port must provide them: `Doorbell` (`Ring()`, plus the port's way of waking
the receiving context) and `Watchdog` (`Arm(window)`, `Kick()`, `ResetCause()`).

### 2. The owner-context model

The runtime knows three things a HAL declares as `constexpr` tables, and never names a core or a part:

| Term | Meaning |
| --- | --- |
| Domain | the unit of ownership in the devicetree (`kb,owner`, ADR-0034 point 3): a set of threads sharing one address space and one presence table. A domain declares its transport: `SharedRegion` (another image reaches it through a declared memory region) or `SameImage` |
| Owner context | one thread that is the only writer of a set of managers and the only user of a set of buses. Its role is `Safety` (no bus; stage 1, liveness gate, watchdog), `Realtime`, `Service` (slow buses; the presence hub) or `Supervisor` |
| Part | anything with a presence: a chip, a group of chips, a platform resource, a register-level stop line, or a logical part over providers |

A two-image part has one domain per image; an SMP part may have one domain per core role in one image; a
single-core part has one domain. The API seen by managers and applications is the same in all three: crossing a
context always goes through a channel (point 5), whether the other context is on another core, in another image or
on the same core.

### 3. Vocabulary (`kb/utils/reading.hpp`, `outcome.hpp`, `presence.hpp`, `type_erasure.hpp`)

```cpp
namespace kb {

enum class Quality : uint8_t { NotYet, Ok, Stale, Failed, OutOfRange, Uncalibrated, Fallback, NotFitted };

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

/// Reader-side ageing: Stale after stale_after_us, Failed after fail_after_us, measured on the reader's clock from
/// the last time sample_seq moved. Cross-domain readers must use the sequence, never sampled_at_us.
struct FreshnessPolicy { uint64_t stale_after_us; uint64_t fail_after_us; };
class Freshness {
 public:
  template <typename T> [[nodiscard]] Reading<T> Judge(const Reading<T>& r, kb::Instant now) noexcept;
};

/// What a mutator did. Done: the effect happened and was verified in this call (owner context only).
/// Accepted: stored at the owner, applied over its next steps; confirmed when the owner's observation shows
/// applied_seq >= ticket. Forwarded: sent to another context; poll the completion. Refused: nothing was done.
enum class OutcomeKind : uint8_t { Done, Accepted, Forwarded, Refused };
struct Outcome {
  OutcomeKind kind{OutcomeKind::Refused};
  kb::Status status{kb::Status::NotReady};
  uint32_t ticket{0U};
  [[nodiscard]] constexpr bool IsDoneOk() const noexcept;
};

enum class CompletionState : uint8_t { Pending, Done, Timeout, Lost };
struct Completion { CompletionState state; kb::Status status; uint32_t detail; };

enum class Presence : uint8_t { NotFitted, Probing, Ok, Degraded, Absent, Faulted, Blocked };
[[nodiscard]] constexpr bool IsUsable(Presence p) noexcept;  // Ok or Degraded

template <typename Part>
struct PresenceEntry {
  Part part{};
  Presence presence{Presence::Probing};
  kb::Status cause{kb::Status::Ok};
  uint32_t detail{0U};       ///< driver code, or the fallback of Degraded
  Part blocked_by{};
  Part root{};
  uint16_t attempts{0U};
};

template <typename Part, std::size_t N>
class PartSet;               ///< a bitset sized by the HAL's part count

namespace detail {
template <typename T> [[nodiscard]] T& ContextAs(void* self) noexcept;              // DEV-KBC-004
template <typename T> [[nodiscard]] const T& ContextAs(const void* self) noexcept;  // DEV-KBC-004
}  // namespace detail
}  // namespace kb
```

The `Outcome` factories for `Done` and `Accepted` take a `kb::runtime::OwnerToken`, which only the owner step
(point 8) can make, so code outside an owner context cannot produce `Done`. `kb/interfaces/refs.hpp` includes
`type_erasure.hpp` instead of defining `ContextAs`; the deviation DEV-KBC-004 moves with it (its `where` changes,
its reason and mitigation do not). A product HAL's application-facing `*Ref` values use this helper and need no
deviation of their own.

### 4. Parts, plan and presence (`part_table.hpp`, `start_runner.hpp`, `presence_hub.hpp`)

```cpp
namespace kb::runtime {

enum class PartKind : uint8_t { Platform, Plant, Feature };  // only Platform is fatal
enum class DepMode : uint8_t { AllOf, AnyOf };               // AnyOf: a logical part over providers
enum class Role : uint8_t { Safety, Realtime, Service, Supervisor };
enum class Transport : uint8_t { SharedRegion, SameImage };

template <typename Part, typename Context, std::size_t MaxDeps = 4U>
struct PartSpec {
  Part part; Context owner; PartKind kind;
  std::array<Part, MaxDeps> deps; uint8_t dep_count; DepMode dep_mode;
  uint32_t budget_ms; uint32_t backoff_ms; uint32_t backoff_max_ms; uint16_t fail_after;
  bool register_level;
};
template <typename Context, typename Domain>
struct ContextSpec { Context context; Domain domain; Role role; int8_t core; uint32_t priority;
                     uint32_t period_us; uint8_t probe_steps_per_step; };
template <typename Domain>
struct DomainSpec { Domain domain; uint8_t image; Transport transport; };

/// What a HAL's table type provides (all constexpr).
template <typename T>
concept PartTable = requires {
  typename T::Part; typename T::Context; typename T::Domain;
  { T::kParts };     // std::array<PartSpec<...>, N>
  { T::kContexts };  // std::array<ContextSpec<...>, M>
  { T::kDomains };   // std::array<DomainSpec<...>, K>
  { T::kLoops };     // control loops: context + actuator parts
};

/// Every rule below, for static_assert. Each part once; dependencies listed earlier and in the same domain;
/// Platform parts depend only on Platform parts; the Safety context owns only register_level parts; every loop's
/// actuators in the loop's domain.
template <PartTable T> [[nodiscard]] consteval bool IsValid() noexcept;
/// All parts whose device sits on one bus have one owner context (bus ids from the generated kb_dt header).
template <PartTable T, std::size_t B>
[[nodiscard]] consteval bool OneOwnerPerBus(const std::array<BusOfPart<typename T::Part>, B>& buses) noexcept;

/// What the runner calls on the HAL's parts (static dispatch; the HAL implements it with a switch, no void*).
template <typename X, typename Part>
concept PartTargets = requires(X& x, const X& cx, Part p, kb::Instant now) {
  { x.BeginProbe(p) } noexcept;                         // reset every probe cursor of p: called on every entry
  { x.Probe(p, now) } noexcept -> std::same_as<ProbeStep>;  // at most one bus transaction
  { cx.Live(p) } noexcept -> std::same_as<Presence>;    // live presence of a serving part, from manager state
  { cx.Fitted(p) } noexcept -> std::same_as<bool>;      // from the generated tree only
};

/// One per owner context, for that context's rows, stepped only by that context.
/// Row states: NotFitted, Blocked, Probing, Serving, Settled(Absent|Faulted), Recovering.
template <PartTable T, typename Targets, typename T::Context Ctx>
class StartRunner {
 public:
  void Step(kb::Instant now, const PresenceView<T>& deps, Targets& targets) noexcept;
  void Publish(SnapshotWriter<ContextPresence<T>>& out) const noexcept;
};

/// Reader-only: merges the presence cells of every context of its domain and of peer domains, derives Blocked
/// with blocked_by and root, ages peers by sequence on the reader's clock (a silent peer's parts read Probing,
/// cause Timeout), answers Missing(required).
template <PartTable T>
class PresenceHub {
 public:
  [[nodiscard]] PresenceEntry<typename T::Part> Entry(typename T::Part p) const noexcept;
  [[nodiscard]] PartSet<typename T::Part, T::kPartCount> Missing(PartSet<typename T::Part, T::kPartCount>) const noexcept;
  void Refresh(kb::Instant now) noexcept;  // copies the cells; reader-side state only
};

[[nodiscard]] Presence PresenceFromHealth(const kb::handlers::HealthRecord& record) noexcept;
[[nodiscard]] Presence PresenceFromFailure(kb::Status status) noexcept;  // NoDevice, CrcMismatch -> Absent
}  // namespace kb::runtime
```

The runner calls `BeginProbe(p)` on every entry to `Probing` (first start, settle re-probe, recovery, unblock), so
no manager can return a cached result from an earlier attempt (B3). `Busy` and `Timeout` during a probe do not spend
the budget. A serving part whose live presence is not usable `fail_after` times in a row goes to `Recovering`.

### 5. Channels (`shared_word.hpp`, `snapshot_cell.hpp`, `request_ring.hpp`, `layout.hpp`, `doorbell.hpp`)

Every channel is a **cell**: a plain struct of `uint32_t` words (standard layout, trivially default constructible,
implicit lifetime, no constructor, no pointer, no function pointer, no `std::atomic` member), accessed only through
`std::atomic_ref<uint32_t>` with explicit memory orders. The same cell type is a static object in a same-image
domain and a member of the platform's shared-region struct in a two-image one (M9). Each word has exactly one
writer; no read-modify-write is ever needed across cores.

```cpp
namespace kb::runtime {

static_assert(std::atomic_ref<uint32_t>::is_always_lock_free);

/// Latest value, one writer. The Seqlock algorithm of kb::handlers over plain words.
template <kb::handlers::SnapshotValue T> struct SnapshotCell;   // seq + words; alignas(atomic_ref required_alignment)
template <kb::handlers::SnapshotValue T> class SnapshotWriter {
 public: explicit SnapshotWriter(SnapshotCell<T>& cell) noexcept; void Publish(const T& v) noexcept; };
template <kb::handlers::SnapshotValue T> class SnapshotFollower {   // one per reader
 public:
  explicit SnapshotFollower(const SnapshotCell<T>& cell) noexcept;
  /// Copies a clean value when one is available, else keeps the last good copy; age is the reader-clock time
  /// since the publish count last moved. Never returns a default value tagged as data.
  [[nodiscard]] Followed<T> Follow(kb::Instant now) noexcept;   // {value, publishes, age_us, ever}
};

/// Commands that run exactly once: one producer context, one owner context. N request slots, C >= N completion
/// records keyed by id. Producer words: head, slots, producer_epoch. Owner words: tail, completions, owner_epoch.
template <kb::handlers::SnapshotValue Req, kb::handlers::SnapshotValue Reply, std::size_t N, std::size_t C = N>
struct RingCell;
template <typename Req, typename Reply, std::size_t N, std::size_t C>
class RingProducer {
 public:
  [[nodiscard]] kb::Outcome Post(const Req& r) noexcept;                     // Forwarded{id} or Refused(Busy)
  [[nodiscard]] kb::Completion Poll(uint32_t id, kb::Instant now, kb::Microseconds deadline,
                                    Reply* reply = nullptr) noexcept;         // writes nothing shared
};
template <typename Req, typename Reply, std::size_t N, std::size_t C>
class RingConsumer {
 public:
  /// Copies each request out, advances tail, runs handler(copy) -> kb::Result<Reply>, writes the completion
  /// (id_begin, payload, id_end last). Never holds a pointer into the ring across the handler.
  template <typename Handler> std::size_t Drain(Handler&& handler, std::size_t max) noexcept;
};

/// Layout of the platform's channel struct: a constexpr signature from a field table the HAL writes with offsetof
/// (sizeof and alignof of each field and of the whole). The region header holds {magic, signature, version}; the
/// owner of the region writes it after zeroing, the other image checks it before use (a Platform part).
struct RegionHeader { uint32_t magic; uint32_t signature; uint32_t version; uint32_t ready; };
template <typename S, std::size_t F>
[[nodiscard]] consteval uint32_t LayoutSignature(const std::array<FieldInfo, F>& fields) noexcept;
}  // namespace kb::runtime
```

Placement: a `SharedRegion` struct is defined once in the HAL, placed by a generated section attribute in a
`NOLOAD` section at the same address in both images (linker `ASSERT`s from the generator, ADR-0033/0034), zeroed by
the region owner before it releases the other core, never constructed. The region must be non-cacheable for every
master or carry the maintenance its channels need (ADR-0032; rule `KB-DT-CHN-003`). A post-build tool compares the
channel symbol's size and the embedded signature in both images.

This amends ADR-0036 point 6: a `kb,domain-channel` gains `kb,transport` (`"shared-region"`, the default, with the
properties it has today, or `"same-image"`, which needs no `memory-region` and no `kb,hsem`). `KB-DT-CHN-001` and
`-003` apply only to shared-region channels; a same-image channel between domains of different images is an error
(`KB-DT-CHN-004`).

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

/// Energise or drive permission. Revoke() is one atomic store from anywhere; Grant() only by the owner context on
/// an explicit request that names the epoch it saw revoked. Every drive command carries its grant's epoch; an
/// owner step forces drive to zero when the epoch moved.
class Authority {
 public:
  void Revoke() noexcept;
  [[nodiscard]] kb::Outcome Grant(uint32_t expected_epoch, OwnerToken) noexcept;
  [[nodiscard]] bool Valid(uint32_t epoch) const noexcept;
  [[nodiscard]] uint32_t Epoch() const noexcept;
};

/// Per domain: one requested[] word per requester (its own), one progress cell per safe worker (its own).
template <std::size_t Requesters, std::size_t Workers> struct SafeLineCell;
class SafeLine {
 public:
  /// Same domain: revoke the domain's authorities, cut every register-level stop line, bump requested[self],
  /// ring the doorbell. Other domain: bump requested[self] and ring; the owner domain's safety context runs
  /// stage 1 at its next step. Never refused, never queued.
  [[nodiscard]] SafeTicket Trip(Requester self) noexcept;
  [[nodiscard]] SafeReport Status(SafeTicket t) const noexcept;
};

enum class TargetState : uint8_t { Pending, Confirmed, VacuousSafe, Unconfirmed, Overdue };

/// What a safe target answers per step: at most one bus transaction.
struct SafeStep { bool done; bool safe; ReadBackProof proof; kb::Status status; };
enum class ReadBackProof : uint8_t { None, Identity, StatusBits, EnableBit, Measurement };

/// Per owner context with safe targets. Step() is called first in every owner step: if any requested[] moved it
/// opens a round and works each target one transaction per step until it is Confirmed (safe with proof),
/// VacuousSafe (absent and never energised since the last confirmed safe state) or reported Unconfirmed. A late
/// target is Overdue and is still worked every step; nothing stops at the deadline.
template <std::size_t Targets>
class SafeWorker {
 public:
  void Step(kb::Instant now) noexcept;
  void Publish(SnapshotWriter<SafeProgress<Targets>>& out) const noexcept;
};
}  // namespace kb::runtime
```

A read-back without proof (`ReadBackProof::None`) can never make a target `Confirmed`: a stuck-at-zero bus does
not prove an output is off (M4). Each handler binding states which proof its chip offers.

### 7. Owner step and liveness (`owner_step.hpp`, `step_budget.hpp`, `liveness_gate.hpp`)

`OwnerStep<Body, ...>` is a composition helper, not a base class (the ADR-0006 register is unchanged). It fixes the
order of every owner-context step and is the only maker of `OwnerToken`:

1. the context's `SafeWorker`;
2. `Body::Realtime(now, token)`;
3. a service slot bounded by `StepBudget{max_transactions, max_us}`: ring drains, one `StartRunner::Step`, one
   diagnostic read;
4. snapshot publishes;
5. the context's `LivenessBeat`.

`LivenessGate<N, P>` in the safety context watches N local beats (the existing `LivenessMonitor`) and P peer
heartbeat cells (sequence moved, reader's clock) and kicks a `kb::iface::Watchdog` only on a clean verdict. Peer
silence becomes presence `Probing(Timeout)` for the peer's parts and Stale then Failed values. The reaction is the
application's; the runtime trips the domain's SafeLine by itself only when the local application context is also
stale (the backstop).

`kb::rtos::ThreadConfig` gains `int8_t core` (`-1`: no affinity), honoured by backends that support it (pinned
create on SMP FreeRTOS) and ignored elsewhere; this is a seam change to `kb/rtos/backend.hpp` `ThreadParams`
reviewed under ADR-0015's backend rules. On SMP targets `kb::rtos::CriticalSection` must be a per-object spinlock,
not a global interrupt mask; the FreeRTOS backend is checked for it.

### 8. Devicetree properties for stop lines (amends ADR-0034 points 5 and 10)

New properties: `kb,stop-critical` (boolean), `kb,safe-level` (`"low"`, `"high"`), `kb,deviation` (id of a hardware
deviation recorded by the board's HAL or board repository). New rules with pass and fail vectors:
`KB-DT-SAF-002` stop-critical line not on an MCU GPIO or timer of the owning domain (it resolves to a
`gpio-controller` under a bus) without a `kb,deviation`; `KB-DT-SAF-003` stop-critical line without
`kb,held-at-reset` equal to `kb,safe-level` backed by `kb,evidence` (warning while `kb,firmware-only`);
`KB-DT-SAF-004` stop-critical line on a strapping, debug, USB or module-reserved pin (SoC data); `KB-DT-SAF-005`
deviation id unknown or expired. The board report lists every stop-critical line with its stage (1 or 2).

`kb,stop-shared` (list of domains) lets another domain cut a stop-critical line it does not own, as an emergency
path that works when the owner is hung. The cut is one atomic write of `kb,safe-level` through a set/reset register
(no read-modify-write) and never a write that energises; only the owner domain re-enables, through an `Authority`
grant. This is the one exception to one owner per pin, and the checker allows it only on stop-critical lines.

### 9. MISRA C++:2023 and the profile

| Item | Treatment |
| --- | --- |
| No heap, exceptions, RTTI, virtual functions | All capacities are template parameters; tables are `constexpr`; dispatch is static (`PartTargets` is implemented by the HAL with a `switch`); no `void*` in `kb::runtime` |
| Type erasure for application `*Ref`s | One helper, moved to `kb/utils/type_erasure.hpp`, deviation DEV-KBC-004 (location updated) |
| Atomics | `std::atomic_ref<uint32_t>` on aligned plain words, explicit orders, lock-freedom `static_assert`ed; 64-bit values as two words under one sequence; no read-modify-write across cores; `fetch_add` only on same-image counters |
| Packing values into words | `std::bit_cast`, as `Seqlock` does; no unions, no `reinterpret_cast` |
| Shared-region placement | a generated section attribute (`KB_SHARED_SECTION`), one documented deviation in the generated file, like `KB_DMA_SECTION` (ADR-0033); no cast from an address to a pointer |
| Objects never constructed in a `NOLOAD` section | cell types are implicit-lifetime and trivially default constructible (`static_assert`); the region owner zeroes the region before the other image starts |
| `consteval` validation | table errors are compile errors with a message naming the rule |
| Functions with side effects in conditions, single exit | code follows the existing kb-core style (result variables, no early return) |

### 10. Migration of the first HAL's local copies

| Local copy in the first product HAL | Replaced by |
| --- | --- |
| `api/<product>/hal/reading.hpp` (`Reading`, `Quality`, `FailedAfter`, `StaleAfter`, `SequenceAge`) | `kb/utils/reading.hpp`; `StaleAfter` is removed (producers do not re-stamp), `FailedAfter` becomes a producer helper that bumps `sample_seq` only |
| `api/<product>/hal/outcome.hpp` (`Outcome`, `Completion`, `CompletionReport`) | `kb/utils/outcome.hpp` (adds `Accepted`, `Refused`, `Lost`) |
| `api/<product>/hal/presence.hpp` generic half (`Presence`, `PresenceEntry`, `IsUsable`) | `kb/utils/presence.hpp`; the product's `PartId` list stays in the HAL as its `Part` enum |
| `api/<product>/hal/ref_support.hpp` | `kb/utils/type_erasure.hpp` |
| `compose/start_plan.hpp`, `compose/domains.hpp` (rules) | `kb/runtime/part_table.hpp`; the product's table stays in the HAL |
| `compose/start_runner.*` | `kb/runtime/start_runner.hpp` |
| `compose/presence_hub.*`, `compose/rails_mirror.hpp` | `kb/runtime/presence_hub.hpp`, `SnapshotFollower` |
| `compose/mailbox.hpp` (plant and trust mailboxes) | `RequestRing` per producer (trust), latest-wins `SnapshotCell` (intents), `SafeLine` (SafeAll) |
| `compose/compose_types.hpp` (`SafeTarget`, `OwnerTask`, `PresenceSnapshot`) | `SafeWorker`, `OwnerStep`, `ContextPresence` |
| `managers/manager_types.*` (`ProbeStep`, presence mapping) | `kb/runtime/part_table.hpp`, `PresenceFromHealth`, `PresenceFromFailure` |

The HAL pins the kb-core release candidate that carries this record's code, deletes its copies in one change, and
keeps its tests: every test of the deleted files is either moved to kb-core (generic behaviour) or kept against the
HAL's table (product behaviour).

## Consequences

- Three HALs share one tested implementation of the parts that held the review's blockers; product code shrinks to
  tables, managers and compositions.
- A safe-stop request can no longer be refused, delayed by other traffic, or confirmed by a dead bus.
- Crossing a core, an image or a thread looks the same to managers; the two-image case costs a declared region, a
  layout signature and a doorbell, all checked before hardware.
- kb-core grows a fifth part and two contracts; every port gains `Doorbell` and `Watchdog` implementations.
- `kb::handlers::Seqlock` and `SnapshotCell` implement the same algorithm on different storage; a later change may
  let the handlers' facades publish into cells, so a handler snapshot can cross images directly.
- The skeleton's local copies are deleted; its tests move or stay as listed.
- HAL authors must write a `PartTargets` switch and a field table for the layout signature by hand; both are short
  and checked by `static_assert`.

## Alternatives considered

| Option | Why not |
| --- | --- |
| Keep the machinery in each HAL | The owner's rule: code two products share goes to kb-core; three copies of the review's blockers |
| A shared kit repository of HAL bases | Ruled out: an earlier attempt at shared manager bases was never adopted by the boards it was written for. Separate shared libraries of domain code (not bases) are allowed; this runtime is mechanism, so it belongs in kb-core |
| Reuse `RequestChannel` across images | It is built on `kb::rtos::Queue` and `EventFlags`, which exist in one image only, and its caller blocks in `Wait` |
| `std::atomic` members in shared structs | Not guaranteed to be implicit-lifetime or layout-stable across two separately linked images; `atomic_ref` on plain words is |
| Multi-producer rings with atomic read-modify-write | Cross-core exclusive access is not guaranteed on every shared memory; one ring per producer needs none |
| A virtual `Manager` base and a registry | ADR-0006: no virtual functions in kb-core; the table plus a `switch` is checked at compile time |
| Type-erased runner targets (`void*` tables) | Spreads the DEV-KBC-004 pattern into the runtime; static dispatch needs no deviation |
| Safe stop as an ordinary high-priority request | Any queue can be full or starved; a monotonic per-requester counter cannot |
| Producer-side `Stale` re-publish | Makes a frozen value look fresh to sequence-based readers (M8) |
