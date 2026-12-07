# ADR-0041: Runtime additions from the first product HAL

Status: Accepted (2026-12-05, maintainer decision). Amends ADR-0037 points 4, 5 and 6. Every addition here is part
of `kb::runtime`, which is **experimental** until the first product HAL's bring-up stages run on the bench and one
ESP32 HAL composition builds against the same tag: each item may land, and change again, as a breaking change
within release candidates, listed in `CHANGELOG.md` under `Changed (experimental)`. None of it is on the interface
list of ADR-0040.

## Context

Mapping the first product HAL (the two-image dual-core one of ADR-0037) onto `kb::runtime` left twelve gaps, G1 to
G12: places where the HAL had to write generic mechanism itself, or follow a convention nothing checks. The same
mapping raised four runtime questions (Q45 to Q48 below) that the maintainer has now answered. This record decides
each gap, adds the ones that are generic mechanism, and rejects the rest with the reason.

The design rules of ADR-0037 hold for every addition: static dispatch, no virtual function (ADR-0024), no heap, cells
of plain padding-free words with one writer per word, MISRA C++:2023 with no new deviation, and a per-call cost stated
in each header's file comment.

## Decision

### Summary

| Gap | Decision | Order | Lives in |
| --- | --- | --- | --- |
| G8 no layout compare across two images | **Add** a build-time layout fingerprint | 1 | `cmake/kb_layout_fingerprint.cmake` |
| G4 `DomainStatus.safe[r]` lacks `overdue` and the first unconfirmed target | **Add** three bytes to `SafeRound` (no size change) | 2 | `presence_hub.hpp`, `safe_line.hpp` |
| G5 nothing checks that each owner context runs a `SafeWorker` | **Add** a worker mark in `SafeProgress`; a context without it holds the round back and shows overdue | 2 | `safe_line.hpp`, `presence_hub.hpp` |
| Q46 a stage-2 target that never confirms | **Add** a release policy on `SafeWorker`: restart only by default, operator release only in a service image | 2 | `safe_worker.hpp` |
| G3 `kb::Reading<T>` is not a `CellValue` | **Add** `ReadingCell<T>` | 3 | `reading_cell.hpp` (new) |
| G9 the hub hides peer and context freshness | **Add** two read-only accessors | 4 | `presence_hub.hpp` |
| G10 no latest-wins command with acknowledgement | **Add** `CommandCell<T>` and its endpoints; a superseded command reads `Lost(Busy)` (Q45) | 5 | `command_cell.hpp` (new) |
| G6 no part kind | **Add** `PartKind` and `PresenceHub::Readiness()` | 6 | `part_table.hpp`, `presence_hub.hpp` |
| G1, G2, G7, G11, G12 | **Reject** (reasons below) | - | - |
| Q47 backstop windows | Start values, measured on the bench | - | the HAL's table |
| Q48 provider switch | Only on a new attempt (`BeginProbe`) | - | the HAL's manager; one kb-core test |

G4, G5 and Q46 share one change because all three change `SafeProgress`, a cell row both images lay out: one layout
change instead of three.

### 1. G8: layout fingerprint instead of a manual version bump

The HAL names the header that defines its shared-region struct. CMake follows every quoted `#include` from it,
resolved against the target's include directories (the HAL's and kb-core's), and hashes the sorted relative paths and
contents of that closure with SHA-256. The first 32 bits become a generated constant both images compile into
`RegionHeader.version`. An unresolved quoted include is a configure error; angle-bracket (standard library) includes
are not followed, and the existing `size_bytes` check stays as the second guard.

Author deviation: the generated header goes in a subdirectory named after the target,
`kb_layout_fingerprint_<target>/`, not directly in the build directory, so that two images built from one tree (each
with its own target) do not overwrite or collide on the same `kb_layout_fingerprint.hpp`.

```cpp
// CMake: kb_layout_fingerprint(TARGET hal_region ROOT compose/region.hpp)
// generated <build>/kb_layout_fingerprint_hal_region/kb_layout_fingerprint.hpp:
namespace kb::generated { inline constexpr uint32_t kLayoutFingerprint = 0x9C41E2A7U; }
kb::runtime::PublishRegionHeader(region.header, kMagic, kb::generated::kLayoutFingerprint, sizeof(Region));
```

| Aspect | Value |
| --- | --- |
| Cost | none at run time (the version word exists); a few milliseconds at configure |
| False positives | a comment edit in the closure changes the value; both images are built from one tree, so this only forces the rebuild they get anyway |
| Test | CMake script tests (`ctest -R kb_layout_fingerprint`): same tree twice gives the same value; an edit two includes deep changes it; an unresolved include fails; an include cycle terminates. `CheckRegionHeader` keeps its `Unsupported` test |
| Mutation | no C++ added; the four script vectors are the catalogue entry for this item |

### 2. G4, G5 and Q46: what a stop round reports, and how a held authority ends

`SafeProgress` (in each `ContextStatus`) gains two bytes and a worker mark; `SafeRound` (in each `DomainStatus`) uses
its three reserved bytes, so `DomainStatus` does not grow.

```cpp
template <std::size_t R> struct SafeProgress {   // 4R + 8 bytes, padding-free
  std::array<uint32_t, R> covered{}; uint16_t unconfirmed{0U}; bool working{false}; bool overdue{false};
  uint8_t first_target{kNone}; uint8_t worker{0U}; uint16_t operator_releases{0U};
};
struct SafeRound { uint32_t covered{0U}; SafeState state{}; uint8_t overdue{0U};
                   uint8_t first_context{kNone}; uint8_t first_target{kNone}; };  // still 8 bytes
[[nodiscard]] SafeRound SafeRow(std::size_t requester) const noexcept;            // PresenceHub
[[nodiscard]] SafeRound PeerSafeRow(Domain d, std::size_t requester) const noexcept;
```

| Field | Meaning |
| --- | --- |
| `SafeProgress::first_target` | during an open round, the first target still `Pending`; after a finished round, the first `Unconfirmed` one; `kNone` (0xFF) otherwise |
| `SafeProgress::worker` | 1 when written by a `SafeWorker` (set in its member initialiser); a context that publishes a default `SafeProgress` has 0 |
| `SafeRound::overdue` | 1 when any owner context is late on any requester (it is `working` and reports `overdue`), or has `worker == 0` (G5: it can never cover a round, so it is late at once), whatever the state of the round |
| `SafeRound::first_context`, `first_target` | the lowest owner-context row that holds the round back (`Working`) or left a target unconfirmed (`Unconfirmed`), and that context's `first_target`. A silent context, one with `worker == 0` and one that is `working` also set them when the state is `Safe` (they hold back the next round); a silent context gives `first_target = kNone`; both are `kNone` when nothing holds the round back. A default `SafeRound` reads `kNone`, a zero-filled one (an unwritten cell) does not: it reads context 0 |

`SafeWorker` and `PresenceHub` gain `static_assert`s that a context has at most 254 targets and the table at most 254
contexts in total (`first_context` is the hub's global context row, not a per-domain index), so both indexes fit a byte
with `kNone` free. A requester in another image now sees a late stop and where it
is stuck, through `PeerSafeRow`. G5 has no `consteval` check: the part table does not see the composition, and a
registry of worker types would be a second table to keep in step. The run-time mark makes a forgotten worker visible
on the first trip, and a host test template (`ExpectEveryOwnerContextHasWorker`) lets a HAL check its composition.

**Q46, a target that never confirms.** ADR-0037 point 6 keeps the `Authority` held while a target stays `Pending`. The
maintainer's answer: in a ship image only a restart releases it; a service image may release it by an explicit,
logged operator action. The policy is a template argument, so a ship image cannot call the release at all.

```cpp
enum class ReleasePolicy : uint8_t { RestartOnly, OperatorInService };
template <std::size_t R, std::size_t N, ReleasePolicy P = ReleasePolicy::RestartOnly> class SafeWorker {
  [[nodiscard]] kb::Outcome OperatorRelease(kb::Instant now) noexcept;  // static_assert(P == OperatorInService)
};
```

`OperatorRelease` is `Refused(NotPermitted)` unless a round is open and `overdue`. Otherwise it closes the round with
every `Pending` target marked `Unconfirmed` (never `Safe`), releases the hold, increments `operator_releases` and
returns `Done(Ok)` (the counter saturates at 65535, it never wraps). It covers every trip the last `Step()` saw,
reported `Unconfirmed`, and does not re-run trips that arrived during the round. It then reads the line again, as
`Step()` does after a release: a trip that landed since the last `Step()` holds the `Authority` again at once, so no
grant can follow before that trip's own round has run. The requester sees `Unconfirmed`; the counter travels in
`ContextStatus`, and the HAL writes the fault-journal entry (kb-core does not log). Choosing `OperatorInService` is a
line in the service composition that a reviewer sees.

| Aspect | Value |
| --- | --- |
| Cost | +4 bytes per `ContextStatus`; `DomainStatus` unchanged; `Refresh` stays O(contexts x requesters); `OperatorRelease` O(N), cold |
| Test | `test_presence_hub.cpp`: overdue reaches a peer through a `DomainStatus` round trip and clears when the round closes; lowest context and target chosen; a context with `worker == 0` makes the round overdue at once; a silent context is named without a target, and an unconfirmed context only when the state is not `Working`; a table of 254 contexts is accepted. `test_safe_worker.cpp`: `first_target` across open and closed rounds; `OperatorRelease` refused before the deadline and with no round, `Unconfirmed` (not `Safe`) after it, hold released, counter moved and saturating; a trip between the last `Step()` and the release holds again, the following grant is refused and the trip is worked by the next round; a trip seen during the round is covered; a round reopened in the same step is released at once when its first trip is past the deadline. Compile-fail: `OperatorRelease` on `RestartOnly`; 255 targets; 255 contexts |
| Mutation | must kill: the overdue copy into `SafeRound` dropped; lowest replaced by highest context; `kNone` replaced by 0; the `worker == 0` branch removed; the overdue precondition of `OperatorRelease` inverted; `Unconfirmed` replaced by `Confirmed` in the release; the release covering `round_` instead of the trips seen; `uncovered_` not cleared; the line not read after the release; a silent context's last `first_target` shown; the unconfirmed branch removed or made independent of the state; the counter wrapping (catalogue RT-07 to RT-22) |

### 3. G3: `ReadingCell<T>`

A `kb::Reading<T>` has padding, so a producer's quality reason cannot cross a cell. `ReadingCell<T>` carries it as
explicit words; the reader's freshness is merged on the far side. The first product HAL's copy moves in.
`ReadingCell` is constrained on a new concept, `ReadingCellValue`: a `CellValue` that is also a whole number of words
(`sizeof(T) % sizeof(SharedWord) == 0`, so no padding to fill).

```cpp
template <ReadingCellValue T> struct ReadingCell { T value; uint32_t quality; uint32_t sample_seq; uint32_t at_lo; uint32_t at_hi; };
[[nodiscard]] constexpr ReadingCell<T> ToCell(const kb::Reading<T>& r) noexcept;
[[nodiscard]] constexpr kb::Reading<T> FromCell(const kb::Reading<ReadingCell<T>>& seen) noexcept;
```

| Reader's verdict (`seen.quality`) | Producer's quality | Result |
| --- | --- | --- |
| `NotYet` or `Failed` | any valid `kb::Quality` word | the reader's verdict |
| `Stale` | `Ok` | `Stale` |
| `Stale` or `Ok` | not `Ok` | the producer's (its reason is more specific) |
| `Ok` | `Ok` | `Ok` |
| any | a word outside `kb::Quality` | `Failed` (a corrupt word is never trusted) |

The last row wins over the first: a corrupt quality word gives `Failed` whatever the reader says, so `NotYet` with a
corrupt word is `Failed`, not `NotYet`. (Author deviation: the first draft of the table said both "the reader's
verdict, any producer" and "any reader verdict with a corrupt word gives `Failed`", which disagree for `NotYet`.)

`sample_seq` and `sampled_at_us` are the producer's, never re-stamped (M8). The struct must be
`kb::utils::PaddingFree` (already the `CellValue` rule) and a whole number of words, so a `T` with odd size adds its
own reserved fields.

| Aspect | Value |
| --- | --- |
| Cost | 16 bytes per cell over `sizeof(T)`; `ToCell` and `FromCell` are one copy each |
| Test | `tests/channels/test_reading_cell.cpp`: every row of the table; a 64-bit time split and joined; a corrupt quality word; a round trip through a `SnapshotCell` and `SnapshotReader`. Compile-fail: a padded `T` (`reading_cell_padded.cpp`) and a `T` that is not a whole number of words (`reading_cell_odd_size.cpp`) |
| Mutation | must kill: each row's branch swapped with its neighbour; `at_hi` shift changed; the range check of the quality word removed (catalogue RT-23 to RT-35) |

### 4. G9: freshness of peers and contexts from the hub

The backstop needs to know how long a peer domain or an owner context has been silent, with its own windows. The hub
already reads those cells; it now says what it saw instead of making the HAL keep second readers on the same cells.

```cpp
struct Freshness { kb::Quality quality; uint64_t age_us; };    // as of the last Refresh(now)
[[nodiscard]] Freshness PeerFreshness(Domain d) const noexcept;
[[nodiscard]] Freshness ContextFreshness(Context c) const noexcept;
```

`age_us` is the time since the cell's sequence last moved, on the hub's clock; `quality` is the hub policy's verdict.
The caller compares `age_us` with its own window, so one hub policy serves backstops with different windows. A value
outside the table returns `{Failed, UINT64_MAX}`.

| Aspect | Value |
| --- | --- |
| Cost | 8 bytes per hub (the time of the last refresh); each accessor O(1), no cell access |
| Test | `test_presence_hub.cpp`: age grows while a context is silent and resets when its sequence moves; a peer read `Failed` past the policy; out-of-range arguments |
| Mutation | must kill: age measured from the wrong instant; the out-of-range branch removed; peer and context readers swapped |

### 5. G10 and Q45: `CommandCell<T>`, a latest-wins command with acknowledgement

The first HAL wrote this twice (an intent across images, a drive command inside one). A command cell carries a
sequence and a payload; the receiver writes a `CommandAck` into its own observation cell; the sender confirms against
it.

```cpp
template <typename T> struct Command { uint32_t seq; uint32_t epoch; T payload; };
template <typename T> concept CommandValue = CellValue<T> && CellValue<Command<T>>;  // no padding after the header
template <CommandValue T> using CommandCell = SnapshotCell<Command<T>>;
struct CommandAck { uint32_t applied_seq; uint32_t epoch; kb::Status status; uint8_t applied; std::array<uint8_t, 2> reserved;
                    void Complete(kb::Status s) noexcept; };   // Take leaves applied 0; Complete sets status and applied
                                                                      // a field of the receiver's observation, padding-free
template <CommandValue T> class CommandSender {                       // one producer context, not copyable
  uint32_t Attach(uint32_t epoch, const CommandAck& ack, uint32_t first_seq = 1U) noexcept;  // returns the epoch used
  [[nodiscard]] kb::Outcome Submit(const T& v) noexcept;              // Pending{seq}; Refused(NotReady) before Attach
  [[nodiscard]] kb::Completion Poll(uint32_t ticket, const CommandAck& ack) const noexcept;
};
template <CommandValue T> class CommandReceiver {                     // the owner context
  void Attach() noexcept;                                             // skips what the cell holds now
  [[nodiscard]] bool Take(T& out, CommandAck& ack) noexcept;          // true for a new, clean command; ack = {seq, epoch}
};
```

| `Poll(ticket, ack)` | Completion |
| --- | --- |
| `ack.epoch` is not the sender's epoch | `Pending` (the ack is of another sender incarnation) |
| `ack.applied_seq == ticket` and `ack.applied` | `Done(ack.status)` |
| `ack.applied_seq == ticket`, not yet `applied` | `Pending` (taken, the receiver has not completed it) |
| `ack.applied_seq` after `ticket` (wrap-aware, `WrapDiff > 0`, and not 0) | `Lost(Busy)`: superseded, effect unknown (Q45) |
| otherwise | `Pending` |

Q45 is answered `Lost(Busy)`: once a newer command has been taken the sender cannot prove whether the older one ran,
and ADR-0037 point 3 never reports an effect the caller cannot prove. Sequence 0 means "none" in a zeroed cell, so
`Submit` skips it on wrap, `Take` never takes it, and `Poll` reads an ack of 0 as "nothing applied" (`Pending`).

The epoch rule replaces the earlier claim that a restarted sender is heard because `Take` compares "differs": with
the sequence alone, a sender that restarts at a lower number meets the old ack (tickets 1 to 4 read `Lost` at once,
ticket 5 reads `Done` with the old command's status while `Take` never applies it). The sender's
`Attach(epoch, ack)` takes the caller's incarnation number and moves it up, one at a time, until it differs from the
epoch in the cell and from the epoch in the receiver's latest `ack`; it returns the epoch used, for the log. The
sequence starts again at 1. `Take` reports a command whose sequence **or** epoch differs from the last one taken and
puts both in the ack, with `applied` 0; the receiver calls `ack.Complete(status)` when it has applied the command, so
an ack published earlier reads `Pending`, not `Done(Ok)`. `Poll` never reads an ack of another epoch as `Done` or
`Lost`. `Submit` before `Attach` is refused (`NotReady`).

What the cell cannot detect: the cell and the ack both wiped (the sender's region is zeroed on its cold boot) while
the receiver keeps running with its remembered last sequence and epoch, and the caller supplies that same epoch
again. The receiver then does not take the first command whose sequence equals the remembered one (that one only),
and its ticket reads `Pending` until the sender's own deadline, never `Done` or `Lost`. The epoch source must
therefore survive the sender's cold boot or be unique per boot: a counter in retained or backup-domain memory, or a
boot-time random (TRNG) word. The HAL that composes the images (using `kb::runtime`'s start code) supplies it, once per
sender start; a counter in plain RAM that is zeroed at boot does not meet it.

A restarted receiver skips the command waiting in the cell (as an owner restart skips a ring queue): its sender stays
`Pending` until its own deadline, as ADR-0037 point 3 requires; a receiver `Attach` that overlaps a write may also skip
the command being written, with the same result. When the cell is torn, `Attach` reads the sequence and epoch from the
first two words, which assumes a little-endian core (`static_assert`). An authority epoch, if needed, is a field of
`T`; the epoch rule of ADR-0037 point 6 is unchanged.

| Aspect | Value |
| --- | --- |
| Cost | the cell is a `SnapshotCell` of `8 + sizeof(T)` bytes; 8 bytes in each endpoint; `Take` is one cell read, `Poll` O(1) |
| Test | `tests/channels/test_command_cell.cpp`: done; superseded reads `Lost(Busy)`; pending; ack of another epoch; wrap through 0; restart at a lower sequence with the old ack present (each command applied once, each ticket reported right); epoch change in flight; epoch wrap; Submit before Attach; the caller repeating the old epoch; the residual wiped-cell case reads `Pending`; an ack published before `Complete` reads `Pending`; receiver restart skips; torn read keeps the last command. `test_channel_threads.cpp`: a sender (restarting once) and a receiver thread under stress, no `Done` without a matching ack |
| Mutation | must kill: `==` and "after" swapped in `Poll`; the skip of 0 removed; "differs" replaced by "greater" in `Take`; the sender's `Attach` ignoring the cell's epoch or the ack's epoch; the epoch left out of `Take` or `Poll`; `Poll` reading an ack that is not `applied` as `Done`; Submit accepted before `Attach` |

### 6. G6: part kind and readiness

```cpp
enum class PartKind : uint8_t { Plant, Feature };               // PartSpec gains: PartKind kind{PartKind::Plant};
enum class ReadyState : uint8_t { Starting, Ready, Degraded };
[[nodiscard]] ReadyState Readiness() const noexcept;            // PresenceHub, own domain
```

`Readiness()` looks at fitted `Plant` parts only: `Starting` while one is `Probing` or `Blocked`, `Ready` when all are
`Ok`, `Degraded` otherwise. A feature never changes it. Whether the start failed stays the entry code's answer (fatal
parts are checked once, ADR-0037 point 4). Two new table rules, each a compile error naming it: a fatal part is a
`Plant`; a `Plant` part does not depend on a `Feature` (a missing feature must not hide a plant part behind
`Blocked`).

| Aspect | Value |
| --- | --- |
| Cost | `PartSpec` grows from 20 to 24 bytes per table row (a one-byte kind plus padding), in flash; `Readiness()` O(parts), called by the application, not per step |
| Test | `test_presence_hub.cpp`: features ignored in each state; `test_part_table.cpp` and compile-fail `table_fatal_feature.cpp`, `table_plant_on_feature.cpp` |
| Mutation | must kill: the `Feature` skip removed; `Starting` and `Degraded` swapped; each new rule's check negated (killed by the compile-fail tests) |

### 7. Rejected gaps

| Gap | Reason |
| --- | --- |
| G1 any-of over provider parts | A HAL concern: the one manager that has a logical part picks its provider, as ADR-0037 point 4 already allows. Revisit when a second product needs it |
| G2 a fatal part that may be not fitted | The per-configuration table already solves it: the part is fatal in the configuration that fits it and a non-fatal, not-fitted row elsewhere. The runtime README documents the pattern |
| G7 `Quality::Uncalibrated` and `Fallback` | Cut when the vocabulary was simplified: a fallback is a `Degraded` presence with its detail. Adding codes would also touch the experimental vocabulary every HAL reads |
| G11 `attempts` and `blocked_by` in `PresenceEntry` | `root` already names the cause of a `Blocked` part; attempt counts belong in the HAL's log, not in a cell both images carry |
| G12 one requester count per domain | Saves 12 bytes in one domain at the price of a per-domain template parameter on every cell type that carries requesters |

### 8. The other runtime answers

| Question | Answer | Effect in kb-core |
| --- | --- | --- |
| Q45 a superseded command | `Lost(Busy)` | the `Poll` table of point 5 |
| Q46 a target that never confirms | held until restart in a ship image; operator release only in a service image | `ReleasePolicy` of point 2 |
| Q47 backstop windows | 250 ms of silence from a peer domain and 20 ms late on the plant context's beat are **start values**. They are measured in the bench step that checks liveness and confirmed or changed there; the measured values and their evidence are recorded when ADR-0037 leaves "provisional" | none: the windows are HAL constants compared with `Freshness::age_us` (point 4) |
| Q48 provider switch | a manager re-chooses its provider only on a new attempt of the logical part, never while it serves; a restart or a fault of the serving provider is the way back | none new: `StartRunner` calls `BeginProbe` only on entry to `Probing`. A host test pins it: no `BeginProbe` while a part is `Serving` |

### 9. MISRA C++:2023

No new deviation. Enum values that travel in cells as `uint8_t` or `uint32_t` (quality, part kind) are converted back
with a range check; an out-of-range word maps to the safe reading (`Failed`, `Working`). The new structs are
`static_assert`ed padding-free. `OperatorRelease` on the wrong policy fails with a `static_assert`, not at run time.
The generated fingerprint header is a `constexpr` constant, not a macro.

### 10. Implementation order

One pull request per row, each with tests, the README section, its header cost line and a `Changed (experimental)`
CHANGELOG entry. The first product HAL re-pins after each and deletes its local copy in the same change.

| Order | Change | Needed before |
| --- | --- | --- |
| 1 | G8 layout fingerprint | the first two-image bench run (cross-core cells) |
| 2 | G4, G5, Q46 in one `SafeProgress` layout change | the bench step that checks the safe stop |
| 3 | G3 `ReadingCell<T>` | readings and observations across images; all three HALs |
| 4 | G9 freshness accessors | the bench step that checks liveness and the backstop (Q47) |
| 5 | G10 `CommandCell<T>` | intents and drive commands; the second HAL's axis command |
| 6 | G6 part kind and readiness | any HAL with optional features |

## Consequences

- The first product HAL deletes its `ReadingCell`, its two command cells, its second freshness readers and its feature
  set; its region `version` constant goes away.
- A forgotten `SafeWorker` and a late stop are visible to a requester in either image instead of reading `Working`.
- A ship image cannot release a held authority without a restart, by construction; a service image can, and the
  release is counted in the status every peer reads.
- `ContextStatus` grows by four bytes; every other cell row keeps its size.
- Each item is a breaking change for HALs within rc tags, which the experimental status allows; the HALs pin exact
  tags (ADR-0012).

## Alternatives considered

| Option | Why not |
| --- | --- |
| A post-build ELF compare of the region symbol (ADR-0037's "later work package") | Needs debug info and a tool in both build flows; the fingerprint is simpler and cannot be forgotten |
| A HAL-maintained list of layout headers for the fingerprint | Drifts from the includes; following the includes cannot |
| `Done` for a superseded command | Reports an effect the sender cannot prove (Q45) |
| A run-time flag for operator release | A ship image would carry the code path; a template argument removes it |
| A timeout that releases a held authority | Re-enables energy without proof the target is safe |
| A `consteval` check that every owner context has a worker | Needs a registry of worker types beside the table; the run-time mark plus a test helper is enough |
| `Readiness()` in the HAL only | Every HAL with features writes the same loop; the part kind is table data kb-core already checks |
