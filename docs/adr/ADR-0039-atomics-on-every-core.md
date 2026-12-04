# ADR-0039: Atomics on every core: one writer means no read-modify-write, no 64-bit atomics, and a checked fallback for cores without atomic instructions

Status: Proposed (draft, 2026-12-03). The number is provisional until the record is merged. Amends ADR-0037 §9
(the "Atomics" row and the Cortex-M0 exclusion). Points 1 and 2 land first; points 3 and 4 (the Armv6-M
library and the probe gate) follow in their own change, and until then the runtime stays out of the M0+ build.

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

### 3. Read-modify-write on cores without atomic instructions: a checked library

Where rule 1 leaves a real two-writer read-modify-write, the code stays standard `std::atomic` of 8, 16 or 32
bits. On Armv6-M and Armv8-M Baseline the compiler emits `__atomic_compare_exchange_N`, `__atomic_fetch_add_N`,
`__atomic_fetch_and_N`, `__atomic_exchange_N` (N = 1, 2, 4). kb-core supplies these in the RTOS backend
(`kb_rtos_atomics`, one boundary file per backend), built on the backend's interrupt-safe mask:

| Backend | Mask | Callable from an interrupt |
| --- | --- | --- |
| FreeRTOS | `portSET_INTERRUPT_MASK_FROM_ISR()` / `portCLEAR_INTERRUPT_MASK_FROM_ISR()` | yes |
| ThreadX | `tx_interrupt_control(TX_INT_DISABLE)` / restore | yes |
| none | not built: on the host the compiler has native atomics; on a chip the none backend is bring-up without interrupts (its locks are no-ops), so a port that runs it on Armv6-M supplies the functions itself | n/a |

- MISRA: the functions have the names the compiler's ABI fixes (`__atomic_*`), which Rule 21.2.1 reserves, and take
  `volatile void*`. This is one deviation record (the next free DEV-KBC number), limited to the one boundary file
  per backend that defines them: no other file may name them. The record cites the GCC libatomic ABI as the
  reason no other name is possible, and the probe gate (point 4) as the evidence that only the listed functions
  are ever called. The same approach is used by the vendor SDKs of multi-core Armv6-M parts and by ESP-IDF for
  its 64-bit atomics.

- The mask makes each call atomic against every other context on the same core, including interrupts, and against
  plain loads and stores (each is one instruction). This is correct only on a single core. A multi-core Armv6-M
  chip (for example a dual Cortex-M0+) uses its SDK's spin-lock implementation instead, selected with the CMake
  option `KB_RTOS_ATOMICS` (`kb`, the default where the backend has one; `sdk`; `off` for cores with atomic
  instructions, where nothing is built).
- 64-bit functions are not provided (rule 2), so a 64-bit atomic that slips in fails to link on every 32-bit
  target instead of taking a hidden lock.
- Memory shared between two images (ADR-0037 cells) stays loads and stores of 32-bit words; no read-modify-write
  crosses a core, so no core-to-core lock is needed.

### 4. The probe gate replaces `is_always_lock_free` asserts

`is_always_lock_free` is false for `std::atomic<uint32_t>` on Armv6-M although its loads and stores are single
instructions, so it cannot express what kb-core needs. The runtime's asserts and the CMake exclusion are removed.
In their place a probe object instantiates every kb-core type that holds an atomic and is cross-built for each
target; the gate reads its undefined symbols with `nm`:

| Target | Allowed undefined `__atomic_*` / `__sync_*` symbols |
| --- | --- |
| Cortex-M4F, M7F (and every core with atomic instructions) | none |
| Cortex-M0+ | only the 1-, 2- and 4-byte functions `kb_rtos_atomics` provides |

The gate runs in `tools/preflight.sh` and in CI next to the cross build. A new part that holds an atomic adds its
types to the probe; the part review checks that it did.

## Consequences

- Counters and statistics lose their `fetch_add`; the code reads the same and costs less.
- `liveness.hpp` stops calling a library on M4 and M7.
- The runtime and the handlers build and are probed on M0+.
- A port for a multi-core Armv6-M chip must choose `KB_RTOS_ATOMICS=sdk`; the port guide says so.
- The handbook gains the rule: "one writer, no read-modify-write; no atomic over 32 bits; every atomic type in the
  probe".

## Alternatives considered

| Option | Why not |
| --- | --- |
| Keep Armv6-M excluded | The owner wants those cores supported; the exclusion also hid the 64-bit finding |
| A kb-core lock type at every read-modify-write call site | DMA would depend on the RTOS part; every call site changes; the lock costs on cores that have the instructions |
| Provide every `__atomic_*` function, 64-bit included | Hides a lock behind code that looks lock-free; a 64-bit value shared across cores would still tear |
| Make every multi-writer protocol load/store-only | An interrupt and a task cannot both spin; exactly-once hand-offs need one atomic step |
