# kb::runtime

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
| `region.hpp` | `RegionHeader`, `PublishRegionHeader`, `CheckRegionHeader` |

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
  touches any channel. A field moved inside the same size is not caught by the header; the post-build layout
  compare is a later work package, so a HAL bumps the region version on every layout change.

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
| `part_table.hpp` | `PartSpec`, `ContextSpec`, the `PartTable` concept, `CheckedTable`/`IsValid` (one message per broken rule), `ProbeStep`, the `PartTargets` concept, `PresenceFromHealth`, `PresenceFromFailure` |
| `start_runner.hpp` | `StartRunner<T, Ctx>` (`NotFitted`, `Blocked`, `Probing`, `Serving`, `Backoff`), `PartRow` (eight bytes, no padding), `ContextStatus<T>` |
| `presence_hub.hpp` | `PresenceHub<T, Domain>` (`Refresh`, `Entry`, `Presences`, `Missing`, `SafeStatus`, `PeerSafeStatus`, `Status`), `DomainStatus<T>` |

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
- A part value outside the table reads `NotFitted` (with `InvalidArgument` from the hub), never another row.

## Safe stop

| Header | What it gives |
| --- | --- |
| `stop_line.hpp` | the `StopLine` concept, `CutAll` (register-level lines only, checked at compile time) |
| `safe_worker.hpp` | `SafeWorker<R, N>`, `SafeStep`, `TargetState`, the `SafeTargets` concept |

- Stage 1: the requester cuts its register-level lines with `CutAll()` and revokes the owner contexts' `Authority`,
  then trips the SafeLine. Stage 2: each owner context calls `SafeWorker::Step()` first in its step, one bus
  transaction per step, round-robin over its targets. On a new trip the step first holds the context's `Authority`
  (revoked, grants refused until a round covered every trip it saw), so a trip from another image takes the drive
  too, at the owner's next step. After a release the worker looks again: a trip during the round's last `StopStep()`
  holds the `Authority` at once. One `Authority` per `SafeWorker`: the hold is one bit, not a count, so workers must
  not share one. A target that stays `Pending` keeps the `Authority` held until it is confirmed or the system
  restarts.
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
