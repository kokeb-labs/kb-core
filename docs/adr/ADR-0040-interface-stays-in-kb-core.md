# ADR-0040: The interface stays in kb-core, guarded by a check instead of a repository

Status: Accepted (2026-12-04, maintainer decision).

## Context

Ports, HALs and drivers build against the contracts in `components/lib/interfaces/inc/` and the `kb::utils`
vocabulary they use. That is the most important surface kb-core has, and the question was whether it should move to
a repository of its own, so that a port pins only the interface and every change to it is a release.

The contracts include no `kb::rtos` header. They use five `kb::utils` headers directly (`status.hpp`, `time.hpp`,
`result.hpp`, `type_erasure.hpp` and, through the `Watchdog` contract, `fault_journal.hpp`), and the journal brings
in `crc.hpp` and `endian.hpp`. The host test port adds `static_vector.hpp`, `ring_buffer.hpp` and
`fixed_string.hpp`. A repository holding only `kb::interfaces` would therefore depend on kb-core while kb-core depends
on it, a cycle. To avoid that, the new repository would have to take `kb::utils` with it (all of it, or a part, which
splits one namespace across two repositories with two versions).

A repository earns its place when its contents release on another cadence, serve other users, need another visibility
or licence, or need CI of their own (vendor SDKs, hardware). The drivers, the ports, the BSPs and the HALs meet that
test. The interface does not: it has kb-core's maintainer, kb-core's cadence and kb-core's users, and a port already
pins a kb-core tag, which fixes the interface version it builds against (ADR-0007, ADR-0012).

## Decision

1. **`kb::interfaces` and `kb::utils` stay in kb-core**, one version with the other parts. No `kb-interfaces`
   repository.
2. **The interface is named once**, in `tools/lint/interface_change.py`: every header under
   `components/lib/interfaces/inc/`, and the `kb::utils` vocabulary headers `status.hpp`, `time.hpp`, `result.hpp`,
   `type_erasure.hpp` and `reset_reason.hpp`.
3. **A change to it is deliberate.** When a pull request changes one of those files, the lines it adds to
   `CHANGELOG.md` must hold an `Interface change` entry that names the ADR behind it, or that says
   `Interface change (editorial)` for comments and formatting only. The check runs in the `Changed files` job of
   `ci.yml` (so the CI gate needs it) and in `tools/preflight.sh`; its tests are `ctest -R kb_lint_unit`. The version
   follows [versioning](../versioning.md): an addition is a minor, a break a major (before 1.0: a minor).
4. **Contracts depend on vocabulary only.** `ResetReason` moves from `fault_journal.hpp` to its own header,
   `kb/utils/reset_reason.hpp`; the `Watchdog` contract, `WatchdogRef` and the host fake include that instead of the
   journal, so no contract depends on a storage format. `fault_journal.hpp` includes it, so existing users are
   unchanged.
5. **What else guards the interface stays as it is:** each port `static_assert`s the concepts (a port that drifts
   from a contract does not build), and the include checker keeps applications out of `kb::interfaces`.

Owner review is not a required status: kb-core has one maintainer, and a required review of one's own pull request
cannot be given. The check above makes the change visible in its place.

## Consequences

- A port pins one repository, kb-core, as today. Moving the in-tree ESP32 port out to `port-esp32` is unaffected.
- An interface change is one pull request, with its CHANGELOG entry and ADR, instead of two pull requests, a tag and
  a re-pin.
- The vocabulary headers listed in point 2 are now part of the interface: changing `kb::Status` (a code, a name) is an
  interface change.
- If the interface one day needs its own cadence or users (a second maintainer, outside ports), this ADR is the one to
  supersede; the list in point 2 is then the starting content of that repository.

## Alternatives considered

| Alternative | Why not |
| --- | --- |
| A `kb-interfaces` repository with all of `kb::utils` | No cycle, but every interface change becomes two pull requests, a tag and a re-pin, for one maintainer and one cadence |
| A repository with only the ten `kb::utils` headers the interface uses | `kb::utils` in two repositories with two versions; a header could drift between them |
| A required code-owner review on the interface paths | Cannot be satisfied with one maintainer; the CHANGELOG check gives the same visibility |
