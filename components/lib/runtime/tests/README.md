# components/lib/runtime/tests/

Host tests of `kb::runtime`, one folder per area. Each folder has single-context unit tests and, where a piece is
shared between threads or cores, a stress test with `std::thread` (test code only). Every review defect the runtime
closes has a regression test written so that it fails on the old behaviour; its name starts with the finding
(`B1:`, `M4:`, ...). The tests also kill every generated and catalogue mutant of the runtime (`ci-mutation.yml`);
the few that cannot change behaviour are listed with their reasons in `docs/assurance/equivalent-mutants.yml`.

| Folder | Pieces |
| --- | --- |
| `channels/` | `SharedWord`, `SnapshotCell`, `SnapshotReader` (quality by age, M7, M8), `CommandCell` (G10), `ReadingCell` (the ADR-0041 quality table), region header |
| `rings/` | `RequestRing` (producer, consumer, completions, epochs, B2), `SafeLine` (B1, M3), `Authority` (M2) |
| `start/` | part table rules at their edges, `StartRunner` (B3), `PresenceHub` (roots, silence, `Missing`, M3), a second table (M10) |
| `safe/` | `StopLine` and `CutAll`, `SafeWorker` (M4, M5), the stage-2-first order of an owner step (B1), a whole stop on threads |
| `compile_fail/` | rules that must not compile: part table rules, a bus line in `CutAll`, a ring size that is not a power of two, a requester index out of range |
