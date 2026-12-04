# ADR-0039: Atomics on every core: one writer means load and store, no 64-bit atomics, and an interrupt mask where a core has no atomic instructions

Status: Accepted (2026-12-04; proposed 2026-12-03, revised on review to the degradable design below). The number is
provisional until the record is merged. Amends ADR-0037 §9 (the "Atomics" row and the Cortex-M0 exclusion). Points 1
and 2 land first; points 3 and 4 (the read-modify-write helper and the symbol gate) follow in their own change, and
until then the runtime stays out of the M0+ build.

## Context

kb-core is cross-built for Cortex-M0+, M4F and M7F, and runs on ESP32 Xtensa and RISC-V. Its parts use
`std::atomic` in three ways:

| Use | Examples | What the compiler makes of it |
| --- | --- | --- |
| Load and store of 8 to 32 bits | flags, `Seqlock` cells, runtime `SharedWord`s | one instruction on every core |
| Read-modify-write (`fetch_add`, `fetch_and`, compare-exchange) of 8 to 32 bits | counters, `CompletionLatch`, request slots, `BusDomain`, `Authority` | inline on Armv7-M, Armv8-M Main, Xtensa and RISC-V with the A extension; a call to `__atomic_*_N` on Armv6-M (M0, M0+) and Armv8-M Baseline (M23), which have no exclusive-access instructions |
| Load and store of 64 bits | `LivenessBeat::last_us_` | a call to `__atomic_load_8` / `__atomic_store_8` on **every** 32-bit core, M4 and M7 included |

Two findings followed:

1. The 64-bit atomic in `liveness.hpp` is a library call on every 32-bit target. No header-check object showed it,
   because those objects instantiate no templates. A product that never linked a libatomic would fail at link
   time; one that linked a lock-based libatomic would take a lock it never asked for.
2. On Armv6-M the read-modify-write calls have no provider: `arm-none-eabi` ships no libatomic. The runtime is
   left out of the M0+ cross build (ADR-0037 §9); handlers and DMA build only because no test there instantiates
   their templates on M0+.

The owner wants Cortex-M0 class cores supported properly, not excluded, and asked whether the design is right.

## Decision

### 1. One writer: load and store, never read-modify-write

A value that only one context writes (a counter of a thread's own steps, a handler's own beats, a statistic kept
by its owner) is updated with a relaxed load followed by a store. A read-modify-write is used only where two
contexts write the same word and the protocol needs it. This is cheaper on every core, not only on M0, and states
the ownership in the code. Each remaining read-modify-write carries a comment naming the two writers.

### 2. No 64-bit atomics in kb-core

No `std::atomic` or `std::atomic_ref` of more than 32 bits. A 64-bit value read by another context goes through a
`Seqlock` (one writer) or is split into 32-bit words each owned by one writer. `LivenessBeat::last_us_` becomes a
`Seqlock<uint64_t>`.

### 3. Read-modify-write where two contexts write: one helper, native or masked, chosen at compile time

Rule 1 removes most read-modify-writes. Each one left (two writers, and the protocol needs one atomic step) calls a
kb-core helper instead of the `std::atomic` member: `kb::core::AtomicRmw` (`FetchAdd`, `FetchSub`, `FetchAnd`,
`FetchOr`, `Exchange`, `CompareExchange`; 8, 16 and 32 bits only). The helper is a header with two bodies, picked by
the compiler's own target macros, so nothing is decided at run time and no virtual call is involved:

| Core | Detected by | Body |
| --- | --- | --- |
| Armv7-M, Armv7E-M, Armv8-M Main, Xtensa, RISC-V with the A extension, the host | everything not listed below | the `std::atomic` member, inline: the same instructions as today |
| Armv6-M (M0, M0+), Armv8-M Baseline (M23), RISC-V without the A extension | `__ARM_ARCH_6M__`, `__ARM_ARCH_8M_BASE__`, `__riscv` without `__riscv_atomic` | a relaxed load, the operation, and a store, between `kb_port_irq_save()` and `kb_port_irq_restore(state)` |

- The mask pair is two plain C functions with kb names, declared in kb-core and defined by the port (port-stm32:
  `PRIMASK`; a port for a multi-core Armv6-M chip: its hardware spin lock plus the mask). kb-core needs no RTOS for
  it, so DMA keeps its dependencies, and no name is reserved: there is no MISRA deviation.
- Plain loads and stores of 8 to 32 bits stay `std::atomic` loads and stores on every core: each is one instruction,
  so a masked read-modify-write and a concurrent load or store still see whole values.
- Correct on one core. Memory shared between two images (ADR-0037 cells) stays loads and stores of 32-bit words; no
  read-modify-write crosses a core.
- A port that has not defined the pair fails to link on the cores that need it, with the pair's name in the error,
  instead of linking a hidden lock.

### 4. A symbol gate replaces the `is_always_lock_free` asserts

`is_always_lock_free` is false for `std::atomic<uint32_t>` on Armv6-M although its loads and stores are single
instructions, so it cannot express what kb-core needs. The runtime's asserts and the CMake exclusion are removed.
In their place a probe object instantiates every kb-core type that holds an atomic and is cross-built for each
target (Cortex-M0+, M4F, M7F); the gate reads its undefined symbols with `nm` and fails on any `__atomic_*` or
`__sync_*` symbol, on every target. A `std::atomic` read-modify-write called directly instead of through the helper,
or any atomic over 32 bits, is caught there. The gate runs in `tools/preflight.sh` and in CI next to the cross
build. A new part that holds an atomic adds its types to the probe; the part review checks that it did.

## Consequences

- Counters and statistics lose their `fetch_add`; the code reads the same and costs less.
- `liveness.hpp` stops calling a library on M4 and M7.
- The runtime and the handlers build and are probed on M0+.
- About 25 read-modify-write calls in six headers (DMA completion and buffer, request channel, bus domain,
  guarded, authority) move to the helper; on cores with atomic instructions the object code is unchanged.
- Every port defines `kb_port_irq_save()` and `kb_port_irq_restore()`; a port for a multi-core Armv6-M chip adds
  its spin lock there. The port guide says so.
- The handbook gains the rule: "one writer: load and store; two writers: `AtomicRmw`; no atomic over 32 bits; every
  atomic type in the probe".

## Alternatives considered

| Option | Why not |
| --- | --- |
| Keep Armv6-M excluded | The owner wants those cores supported; the exclusion also hid the 64-bit finding |
| Supply the compiler's `__atomic_*_N` library in the RTOS backend (this record's first draft) | The names are reserved (MISRA Rule 21.2.1), so a deviation; the lock hides behind code that reads as lock-free; DMA's atomics would depend on the RTOS backend |
| A kb-core lock at every read-modify-write call site, on every core | Costs a mask on cores that have the instructions; the helper costs nothing there |
| Provide every `__atomic_*` function, 64-bit included | Hides a lock behind code that looks lock-free; a 64-bit value shared across cores would still tear |
| Make every multi-writer protocol load/store-only | An interrupt and a task cannot both spin; exactly-once hand-offs need one atomic step |
