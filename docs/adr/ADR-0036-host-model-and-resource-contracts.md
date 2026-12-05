# ADR-0036: The host model, and how interrupts, timers and channels are claimed

Status: Accepted, provisional until K7 v1 (owner decision, 2026-12-05). Points 1-2 (host model, fault injection) and the vocabulary of
DMA stream, domain channel and output channel are settled. The rules of points 3-6 are deferred to K7 v2. The number is provisional
until the record is merged.

## Context

With the board in devicetree (ADR-0034), the same tree can drive a PC build of a HAL, and the scarce resources that
fail quietly on hardware (interrupt vectors, timers, DMA streams, memory shared between cores) can be claimed in the
tree and checked before anything runs. "Channel" is used for three things in the plans; this record names them
apart: a **DMA stream** (a hardware request path), a **domain channel** (data passed between cores), and an
**output channel** (one output of a multi-output chip, such as one valve of a driver chip).

## Decision

1. **Host model.** `components/ports/host` builds a HAL from the same merged tree as the target. For each device
   node it creates a simulated device by compatible: a chip model registered by the driver's test support, or, when
   there is none, a recorder that answers zeros and is listed in the board report. Time is virtual and advances only
   when the scenario says so; runs are seeded and repeatable.
2. **Fault injection.** A scenario file names nodes by label or alias and injects, at a transaction count or a
   virtual time: NAK, timeout, a stuck bus, a flipped bit, a missing or repeated interrupt, a DMA overrun, a lost
   domain-channel slot. HAL repositories run these scenarios in pull-request CI. kb-core owns the injection points in
   its host bus doubles (`components/lib/interfaces/host/`); it holds no scenario of a product.
3. **Interrupts: one owner per vector.** A peripheral node's `interrupts` property names its vectors, and
   `kb,irq-owner` says who defines the handler: `"vendor"` (generated code calls into the port) or `"port"`. The
   vector belongs to the domain that owns the node; on a dual-core part it is enabled on that core only. The path is
   vector, port shim, kb-core `IrqSink`, queue, thread of the owner domain, with no blocking and no allocation in the
   handler. Rules: `KB-DT-IRQ-001` a vector claimed by two nodes or two domains; `KB-DT-IRQ-002` a priority above
   the RTOS limit (R7 covers the DMA ones). `KB-BSP-006` checks the link map: each vector symbol is defined once, by
   its declared owner.
4. **Timers.** A timer is a node with `kb,owner` and `kb,timer-use`: `timebase`, `pwm`, `capture`, `trigger` or
   `free`. PWM users point at it with the standard `pwms` property; ADC and DMA triggers with `kb,trigger`. Rules:
   `KB-DT-TIM-001` channels of one timer asking for different frequencies; `KB-DT-TIM-002` the timebase timer
   (`chosen { kb,timebase = &tim; }`) used for anything else; `KB-DT-TIM-003` a timer claimed by two domains.
5. **DMA streams.** Devices claim streams with the standard `dmas` and `dma-names`, with the controller's cells
   (stream, request, configuration). A stream is claimed once (R1), from the domain that owns it (R12); ESP32 GDMA
   streams are counted, not numbered (R8).
6. **Domain channels.** Data between cores goes through a `kb,domain-channel` node: `kb,producer`, `kb,consumer`,
   `kb,kind` (`snapshot` or `queue`), `kb,slots`, `kb,slot-bytes`, `memory-region` (a `kb,memory-region` whose
   `kb,domains` holds both cores) and an optional hardware semaphore `kb,hsem`. Rules: `KB-DT-CHN-001` the region is
   not visible to both domains, `-002` regions or semaphores claimed twice, `-003` a cacheable region without the
   maintenance the channel needs (ADR-0032). A bus is never shared between domains: the other domain uses a channel.
7. **Output channels** are child nodes of their chip (`channel@N`) with `kb,safe-state`; they appear in
   `kb_dt_<domain>.hpp` by alias.

## Consequences

- An application and its HAL run on a PC with the target's tree, and fault paths are tested before the bench.
- Double claims of vectors, timers, streams and shared memory fail in `kb dt check`, not on hardware.
- Every driver that wants realistic host scenarios ships a chip model; without one the scenario still runs and the
  report says what was only recorded.

## Alternatives considered

- A separate host description: a second truth that drifts.
- Run-time claiming of vectors, timers and streams: late failure, and non-deterministic on two cores.
- Shared buses guarded by a cross-core lock: hides contention and makes timing depend on the other core.
