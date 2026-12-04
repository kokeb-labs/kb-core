# ADR-0037: The product-HAL runtime: owner contexts, cells and the safe stop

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
| M1 | A logical part over two providers was blocked when either provider was missing |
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
`RequestChannel`, `OwnerAccess` and `OwnerHeld`, `ServiceKey`, `HealthTracker`, `LivenessMonitor`, ADR-0009,
ADR-0010, ADR-0016) but nothing a product HAL can use across images, nothing that knows about parts, and no
safe-stop machinery. The owner's rule is that generic mechanism two products really share moves into kb-core by
ADR; shared code with domain meaning (a valve bank, an axis) may live in a separate shared library instead, never
as a base-class kit. This record adds only what those building blocks do not already give.

## Decision

### 1. Two homes

| What | Part | Namespace | Who may include it |
| --- | --- | --- | --- |
| Vocabulary the application sees | `kb::utils` (existing part) | `kb` | everyone |
| Machinery the HAL runs | `kb::runtime` (new part, `components/lib/runtime/`) | `kb::runtime` | the HAL only |

Layering becomes `utils <- rtos <- interfaces <- handlers <- runtime` (amends ADR-0001). `kb::runtime` depends on
all four parts below it; nothing below depends on it. It is header-only like the other parts (`inc/kb/runtime/`),
has no boundary file, and builds alone with its declared parts.

One small contract is added to `kb::interfaces` (an ADR-0006 concept with a `*Ref` and a host fake), because every
product HAL needs it and every port must provide it: `Watchdog` (`Arm(window)`, `Kick()`, `ResetCause()`). A
doorbell contract is deferred: stage 1 of a stop is a direct cut (point 6), and every cross-domain consumer today is
periodic and polls its cells. It is added when a bench measurement shows a latency need.

### 2. The owner-context model

The runtime knows three things a HAL declares as `constexpr` tables, and never names a core or a part:

| Term | Meaning |
| --- | --- |
| Domain | the unit of ownership in the devicetree (`kb,owner`, ADR-0034 point 3): code that shares one address space and one presence table. A two-image part has one domain per image; an SMP part may have one domain per core role in one image; a single-core part has one domain |
| Context | one thread. Each domain has one **safety context** (highest priority, owns no bus: cuts its register-level stop lines, judges liveness, kicks the watchdog, runs the presence hub and publishes the domain status) and one or more **owner contexts** (the only writer of a set of managers and the only user of a set of buses) |
| Part | anything with a presence: a chip, a platform resource, a provider. One part per chip by default |

How another image is reached (a shared region or the same image) is a devicetree fact the board binding uses for
placement; the C++ types are the same either way. Crossing a context always goes through a cell (point 5).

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

`kb::Status` gains `NotPermitted`: a refusal by policy (a mode whose parts are missing, a drive without
authority), not a caller's mistake (`InvalidArgument`) and not a busy resource (`Busy`).

Nothing outside an owner context can produce `Done`, by structure: a non-owner holds only channel endpoints (a
`SnapshotReader`, an intent cell, a `RingProducer`, a `SafeLine`), and none of them returns `Done`; the handlers
below are already guarded by `ServiceKey`. A caller's deadline is the caller's own: it compares its own clock, so
there is no `Timeout` completion.

`kb/interfaces/refs.hpp` includes `type_erasure.hpp` instead of defining `ContextAs`; the deviation DEV-KBC-004
moves with it (its `where` changes, its reason and mitigation do not). A product HAL's application-facing `*Ref`
values use this helper and need no deviation of their own.

### 4. Parts, plan and presence (`part_table.hpp`, `start_runner.hpp`, `presence_hub.hpp`)

```cpp
namespace kb::runtime {

template <typename Part, typename Context>
struct PartSpec { Part part; Context owner; bool fatal; std::array<Part, kMaxDeps> deps; uint8_t dep_count;
                  uint32_t budget_ms; uint32_t backoff_ms; uint32_t backoff_max_ms; };
template <typename Context, typename Domain>
struct ContextSpec { Context context; Domain domain; bool safety; int8_t core; uint32_t priority;
                     uint32_t period_us; };

/// What a HAL's table type provides (all constexpr): Part, Context and Domain enums (dense from 0),
/// kRequesters (SafeLine requesters per domain), kParts and kContexts.
template <typename T> concept PartTable;

/// Each broken rule is a compile error naming it: each part and context once, in enum order; dependencies listed
/// earlier and owned in the same domain; fatal parts depend only on fatal parts; the safety context owns only
/// fatal parts (it owns no bus).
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
  [[nodiscard]] DomainStatus<T> Status() const noexcept;  // published only on a clean liveness verdict
};
/// {parts[N] (PartRow: presence, cause, root row, detail), safe[R] (SafeRound: covered round, state)}; padding-free.
template <PartTable T> struct DomainStatus;

[[nodiscard]] constexpr Presence PresenceFromHealth(const kb::handlers::HealthRecord& record) noexcept;
[[nodiscard]] constexpr Presence PresenceFromFailure(kb::Status status) noexcept;  // NoDevice, CrcMismatch,
                                                                                    // Timeout -> Absent
}  // namespace kb::runtime
```

Only a `fatal` part stops a start: the entry code checks it once (a shared region, a clock), and the runner never
probes it. Every other part starts, fails, backs off (doubling to its ceiling) and is probed again for ever; the
application refuses the modes whose parts are `Missing()`. The runner calls `BeginProbe(p)` on every entry to
`Probing` (first start, after a back-off, when a dependency comes back), so no part can answer from an earlier
attempt (B3). It makes one `Probe()` call per step, round-robin; `Busy` and `Timeout` are retried within the
attempt, and the attempt's budget still ends it. The budget is the part's own effort, not wall time: each `Probe()`
call costs one step period of the owner context (`period_us`, which such a context must declare; checked at compile
time), so parts that probe at the same time share the turns and each still gets its whole budget (review 2, B2:
charged as wall time, healthy parts that started together timed out together for ever). A failed probe that reports
`Ok` is shown `Faulted` with cause `Fault`. A serving part whose live presence is `Faulted` or `Absent` goes to
`Backoff`; when a part goes `Faulted` is the handler's fault threshold, not a second counter here. With K parts
probing, one part's turns are K steps apart, so a wall-clock timeout inside a handler's own start plan stretches by
the number of parts probing; a handler binding sizes those timeouts with that in mind.

A logical part over two providers (M1) is not a kb-core concept: the one manager that has it picks its provider
itself, with two provider parts in its table, so a missing provider blocks only what needs it. It moves to kb-core
when a second product needs it.

### 5. Channels (`snapshot_cell.hpp`, `region.hpp`, `request_ring.hpp`)

Every channel is a **cell**: a plain struct of `SharedWord`s (standard layout, trivially default constructible,
implicit lifetime, no constructor, no pointer, no function pointer, no `std::atomic` member), accessed only through
`std::atomic_ref<uint32_t>` with explicit memory orders. The same cell type is a static object in a same-image
domain and a member of the platform's shared-region struct in a two-image one (M9). Each word has exactly one
writer; no read-modify-write is ever needed across cores.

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

Rings are for exactly-once commands only (secure-element operations, service moves, configuration pushes,
SDO-driven writes); a setpoint or an intent is a latest-wins `SnapshotCell`, confirmed by `applied_seq` in the
receiver's observation. A ring record carries the request's id twice; ids are never reused within 2^32 posts, so a
record with the ticket's id proves the request ran, also after an owner restart. A slot is posted again only once
the request N posts back completed (or its owner restarted and skipped it), so a request still running is never
reported `Lost`. A ring has one producer context: two live producers on one ring would race on a slot word by word,
which no plain-word ring can detect, so each producer context gets its own ring and an endpoint cannot be copied. A
restart of the producer context (its new run's `Attach()`) cuts off what the old run left queued; an owner restart
skips the queue. Id 0 comes once every 2^32 posts and is a ticket like any other.

Placement: a shared-region struct is defined once in the HAL, placed by a generated section attribute in a
`NOLOAD` section at the same address in both images (linker `ASSERT`s from the generator, ADR-0033/0034), zeroed by
the region owner before it releases the other core, never constructed. The region must be non-cacheable for every
master or carry the maintenance its channels need (ADR-0032; rule `KB-DT-CHN-003`). The `RegionHeader` catches a
mismatched build at run time (magic, version, region size). A post-build tool that compares the region symbol's size
and layout in both images is a later work package, not part of this change: until it lands, a field moved inside the
same size between two images passes the start check, so a HAL bumps the region `version` on every layout change.

This amends ADR-0036 point 6: a `kb,domain-channel` gains `kb,transport` (`"shared-region"`, the default, with the
properties it has today, or `"same-image"`, which needs no `memory-region` and no `kb,hsem`). `KB-DT-CHN-001` and
`-003` apply only to shared-region channels; a same-image channel between domains of different images is an error
(`KB-DT-CHN-004`).

The status of a domain travels in two kinds of cell: one `ContextStatus` per owner context (the presence of its
parts and its stop progress; its sequence moving is the context's heartbeat) and one `DomainStatus` per domain,
published by the safety context only while its liveness verdict is clean (its sequence moving is the domain's
heartbeat for its peers). The `DomainStatus` carries, per SafeLine requester, the round every owner context of the
domain covered and its state, so a requester in another domain sees its stop complete (`PeerSafeStatus`, review 2,
M3).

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
template <std::size_t R, std::size_t N>
class SafeWorker {
 public:
  SafeWorker(const SafeLineCell<R>& cell, Authority& authority, uint32_t deadline_ms) noexcept;
  template <SafeTargets X> void Step(kb::Instant now, X& targets) noexcept;
  [[nodiscard]] const SafeProgress<R>& Progress() const noexcept;  // {covered[R], unconfirmed, working, overdue}
};
}  // namespace kb::runtime
```

A stop is written out by the requester: stage 1 first (`CutAll()` on its register-level lines and `Revoke()` on the
owner contexts' `Authority`; another domain cuts the lines it may cut directly, `kb,stop-shared`, point 8), then
`Trip()`, which asks every owner context of the domain for stage 2. The trip is tied to the authority in the owner
context, not left to the requester: when its `SafeWorker` sees a counter move, the first thing its step does is
`Hold()` the context's `Authority` (revoke, and refuse grants with `NotPermitted`), before the step's real-time work.
So a trip from another image, which cannot reach the `Authority`, still takes the drive away, and an operator reset
that arrives while stage 2 works is refused; the hold is released when a round has covered every trip the worker
saw (review 2, B3). A trip from another image cannot revoke this image's `Authority` itself, so it takes effect at
the owner's next step; one that lands during a step's real-time work takes the drive at the next step, and its stop
lines are already cut by stage 1. Right after a release the worker looks at the counters again, so a trip that lands
during the round's last `StopStep()` holds the `Authority` before any grant later in the same step (review 2, n1).
Each owner context has its own `Authority` and its own `SafeWorker`: the hold is one bit, not a count, so two workers
sharing one `Authority` would let the first round to close release it while the other still works (review 2, n3). A
target that stays `Pending` for ever (energised, then its bus died) keeps the `Authority` held for ever: no grant is
possible until it is confirmed or the system restarts. That is the safe choice; a HAL plans the recovery path for
it.

The worker opens a round over the trips it has seen and works its targets one transaction per step: safe with a
proving read-back is `Confirmed`, safe without proof is `Unconfirmed` (a stuck-at-zero bus does not prove an output
is off, M4), a target absent and never energised since its last confirmed safe state is `VacuousSafe`, anything else
stays `Pending` and is worked again. A trip during an open round does not restart it (a requester that trips every
step would keep target 0 the only one worked): the next round covers it and opens as soon as the open one closes. A
round is `overdue` once its deadline has passed since the first trip it covers, is still worked every step, and a
new trip never clears the flag; nothing stops at the deadline (M5; review 2, B1). The presence hub combines the
progress of every owner context into `Working`, `Safe` or `Unconfirmed` for a round (M3).

Which proof a chip's read-back gives (an identity, status bits, an enable bit, a measurement) is stated by its
handler binding, which sets `proven`. The `Authority` epoch is needed: after a stop and a re-grant, a latest-wins
intent cell still holds the setpoint from before the stop; the epoch makes the owner ignore it until a fresh command
arrives (M2).

### 7. Step order and liveness

There is no step helper. Each owner context's `Step()` is written out in the composition in this order, which a
reviewer sees and a host test of the B1 scenario checks:

1. `safe.Step(now, targets)`: stage 2, always first (B1); on a new trip it holds the context's `Authority` before
   anything else;
2. the context's real-time work, at most one bus transaction per bus;
3. ring drains (exactly-once commands);
4. `runner.Step(now, hub_presences, targets)`: at most one probe step;
5. publish the observations and the `ContextStatus` (presence rows and safe progress);
6. the context's liveness beat.

A real-time step does at most one bus transaction per bus; multi-chip work stores targets and returns
`Pending{target_seq}`, applied over the next steps (M6). The safety context's step is: cut its lines if tripped
locally, `hub.Refresh(now)`, and on a clean `LivenessMonitor` verdict `watchdog.Kick()` and publish the
`DomainStatus`. A peer is watched by a `SnapshotReader` on its `DomainStatus` cell: a silent peer's parts read
`Probing` with cause `Timeout`, its values Stale then Failed. The reaction is the application's; the HAL trips its
own SafeLine only when the local application context is also stale (the backstop).

`kb::rtos::ThreadConfig` gains `int8_t core` (`-1`: no affinity), honoured by backends that support it (pinned
create on SMP FreeRTOS) and ignored elsewhere; this is a seam change to `kb/rtos/backend.hpp` `ThreadParams`
reviewed under ADR-0015's backend rules. On SMP targets `kb::rtos::CriticalSection` must be a per-object spinlock,
not a global interrupt mask; the FreeRTOS backend is checked for it.

Owner code calls its own handlers through `OwnerHeld` (the owner's hold and `ServiceKey`, ADR-0016), never through
`Guarded` (two locks per call) and never through `OwnerAccess::Request` (which would wait on itself). When it needs
more of the chip than the handler's commands give, `OwnerHeld::WithDriver(now, fn)` runs `fn(driver)` inline and
records the outcome in the handler's health at the owner step's `now`; `HandlerCore::WithDriver(key, now, fn)` is
the path under it. `fn` is a `DriverFn` (noexcept, returns a `kb::Result`). The handler sees only that result, so
`fn` must not keep the reference and must not restart, reconfigure or energise the chip outside the handler's model
(its start plan, its cached state, the owner's `Authority`).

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
| No heap, exceptions, RTTI, virtual functions | All capacities are template parameters; tables are `constexpr`; dispatch is static (`PartTargets` and `SafeTargets` are implemented by the HAL with a `switch`); no `void*` in `kb::runtime` |
| Type erasure for application `*Ref`s | One helper, moved to `kb/utils/type_erasure.hpp`, deviation DEV-KBC-004 (location updated) |
| Atomics | `std::atomic_ref<uint32_t>` on aligned plain words, explicit orders, lock-freedom `static_assert`ed (so the runtime needs lock-free 32-bit atomics: Cortex-M3 and up, ESP32 Xtensa, RISC-V with the A extension; not Armv6-M, where the cross build leaves it out); 64-bit values as two words under one sequence; no read-modify-write across cores; `Authority` is a same-image `std::atomic` |
| Packing values into words | `kb/utils/words.hpp`, shared with `kb::handlers::Seqlock`: `std::bit_cast` of the value into a `std::byte` array, then shifts into 32-bit words (`ToWords`) and back (`FromWords`), the tail bytes zero. No `memcpy` (Rule 24.5.2), no unions, no `reinterpret_cast`, no deviation. A cell value must be `kb::utils::PaddingFree`: shifting a padding byte would read an indeterminate value (undefined behaviour), so the compiler proves every byte is a field by evaluating `ToWords(T{})` in a constant expression, where such a read, or a pointer, does not compile. Floats are allowed. A type with padding adds explicit reserved fields, which also fixes the layout two images share. kb-core's own cell rows (`PartRow`, `SafeRound`) are eight bytes with no padding, `static_assert`ed. An earlier draft of this point used `memcpy` under a deviation (DEV-KBC-005); it was withdrawn before merge for this design, which needs none |
| Shared-region placement | a generated section attribute (`KB_SHARED_SECTION`), one documented deviation in the generated file, like `KB_DMA_SECTION` (ADR-0033); no cast from an address to a pointer |
| Objects never constructed in a `NOLOAD` section | cell types are implicit-lifetime and trivially default constructible (`static_assert`); the region owner zeroes the region before the other image starts |
| `consteval` validation | table errors are compile errors with a message naming the rule |
| Functions with side effects in conditions, single exit | code follows the existing kb-core style (result variables, no early return) |

### 10. Hot paths

1. **Hot paths bind at compile time.** Inside an owner context, the control loop, manager, handler, driver and port
   are templates on concepts, instantiated with concrete types by the composition, so the chain can inline end to
   end. A cell publish or read, a safe-worker step and a start-runner step have no virtual call, no pointer to a
   function and no type erasure.
2. **Type-erased `*Ref` values only at cold boundaries**: the application-facing API where an application is built
   without knowing the concrete type, and run-time choices made once at start. Never inside a real-time step, never
   per bus transfer when the type is known at build time.
3. **Owner code calls its handlers directly**, through `OwnerHeld`; full chip access goes through
   `OwnerHeld::WithDriver`, not around the handler.
4. **No lock and no queue on a real-time path.** `Guarded<H>` is for slow devices shared by several contexts
   (ADR-0009 model G), never for a real-time owner.
5. **Cells copy small plain structs** (at most `kMaxCellBytes`, 1024 bytes): what a consumer needs per step, not
   buffers. Large data stays in its owner and is asked for through a request.
6. **Crossing a context costs a copy and a period, by design.** A loop that needs an actuator every step runs in
   that actuator's owner context.

Every runtime header states its per-call cost in its file comment.

### 11. Migration of the first HAL's local copies

| Local copy in the first product HAL | Replaced by |
| --- | --- |
| `api/<product>/hal/reading.hpp` (`Reading`, `Quality`, `FailedAfter`, `StaleAfter`, `SequenceAge`) | `kb/utils/reading.hpp` and `kb::runtime::SnapshotReader`; `StaleAfter` is removed (producers do not re-stamp), `FailedAfter` becomes a producer helper that bumps `sample_seq` only |
| `api/<product>/hal/outcome.hpp` (`Outcome`, `Completion`, `CompletionReport`) | `kb/utils/outcome.hpp` (`Done`, `Pending`, `Refused`; `Pending`, `Done`, `Lost`) |
| `api/<product>/hal/presence.hpp` generic half (`Presence`, `PresenceEntry`, `IsUsable`) | `kb/utils/presence.hpp`; the product's `PartId` list stays in the HAL as its `Part` enum |
| `api/<product>/hal/ref_support.hpp` | `kb/utils/type_erasure.hpp` |
| `compose/start_plan.hpp`, `compose/domains.hpp` (rules) | `kb/runtime/part_table.hpp`; the product's table stays in the HAL |
| `compose/start_runner.*` | `kb/runtime/start_runner.hpp` |
| `compose/presence_hub.*`, `compose/rails_mirror.hpp` | `kb/runtime/presence_hub.hpp`, `SnapshotReader` |
| `compose/mailbox.hpp` (plant and trust mailboxes) | `RequestRing` per producer (trust), latest-wins `SnapshotCell` (intents), `SafeLine` (SafeAll) |
| `compose/compose_types.hpp` (`SafeTarget`, `OwnerTask`, `PresenceSnapshot`) | `SafeWorker`, the written-out step order (point 7), `ContextStatus` |
| `managers/manager_types.*` (`ProbeStep`, presence mapping) | `kb/runtime/part_table.hpp`, `PresenceFromHealth`, `PresenceFromFailure` |

The HAL pins the kb-core release candidate that carries this record's code, deletes its copies in one change, and
keeps its tests: every test of the deleted files is either moved to kb-core (generic behaviour) or kept against the
HAL's table (product behaviour).

## Consequences

- Three HALs share one tested implementation of the parts that held the review's blockers; product code shrinks to
  tables, managers and compositions.
- A safe-stop request can no longer be refused, delayed by other traffic, or confirmed by a dead bus.
- Crossing a core, an image or a thread looks the same to managers; the two-image case costs a declared region and
  a region header, both checked before hardware.
- kb-core grows a fifth part and one contract (`Watchdog`), not two; every port gains a `Watchdog`
  implementation.
- Owner-context code calls its handlers through `OwnerHeld`, never `Guarded`.
- `kb::handlers::Seqlock` and `SnapshotCell` implement the same algorithm on different storage; a later change may
  let the handlers' facades publish into cells, so a handler snapshot can cross images directly.
- The skeleton's local copies are deleted; its tests move or stay as listed.
- HAL authors write a `PartTargets` switch and a `SafeTargets` switch by hand; both are short and checked by
  concepts.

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
| A helper type for the step order | Hides the order a reviewer must see; a test catches a wrong order |
| An owner token to guard `Done` | A non-owner holds only channel endpoints that cannot return `Done`; the handlers already take a `ServiceKey` |
| A field table and layout signature for the shared region | A hand-written table drifts from the struct; the region header plus the post-build compare (a later work package) catches a mismatch |
