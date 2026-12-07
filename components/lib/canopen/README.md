# kb::canopen

**Status: experimental** ([ADR-0038](../../../docs/adr/ADR-0038-canopen-device.md); the API may change in any release
candidate without a deprecation period; pin an exact kb-core tag). Leaving experimental: see
[Experimental parts](../../../docs/versioning.md#experimental-parts).

The CANopen device side of a product HAL. Today the part holds one header, the CiA 402 drive tables; the stack glue,
the device node and the object-dictionary binding of ADR-0038 join it in later work packages. Used only by the HAL.

## `kb/canopen/cia402.hpp`

Pure `constexpr` data and functions: no heap, no exceptions, no virtual functions, no state of their own, no stack or
SDK type. The node's owner context calls them; the drive does the work.

| Piece | What it gives |
| --- | --- |
| `State` | The eight states of the CiA 402 state diagram |
| `Trigger`, `DecodeControlword()` | A controlword (and the previous one, for the fault-reset edge) to a command; the internal events (reset, init done, fault, reaction done, stop done) |
| `Next(state, trigger, quick_stop_option)` | Transitions 0 to 16 as a table: the `Step` says whether a transition applies, which, where to and the `Action` the drive must do (`None`, `Configure`, `Enable`, `Disable`, `Shutdown`, `DisableOperation`, `QuickStop`, `FaultReaction`) |
| `Statusword()`, `StateOfStatusword()` | The statusword of the state the drive **applied** plus the observed flags (voltage enabled, warning, remote, target reached, internal limit); and a master's view back from a statusword |
| `StopKindFor()`, `QuickStopStays()` | Option codes 0x605A to 0x605E as data: code to `StopKind` (`Coast`, `SlowRamp`, `QuickRamp`, so the slow-down ramp 0x6084 and the quick-stop ramp 0x6085 stay apart); a code the table does not support is `OutOfRange`, and `StopKindOrCoast()` turns it into Coast so that a stop always stops |
| `AbortConnectionTrigger()` | Option 0x6007 (what a lost master does) as the trigger it raises |
| `Mode`, `SupportedModesBit()`, `IsKnownMode()` | The values of 0x6060 and 0x6061 and the bitmap of 0x6502 |

How a caller uses it:

```cpp
const kb::canopen::Trigger t = kb::canopen::DecodeControlword(state, controlword, previous_controlword);
const kb::canopen::Step step = kb::canopen::Next(state, t, quick_stop_option);   // 0x605A
if (step.taken) {
  // Ask the drive for step.action. Move `state` to step.to only when the drive reports it applied.
}
const uint16_t statusword = kb::canopen::Statusword(applied_state, flags_from_observation);
```

Rules of the table:

- The table never enables a drive. `Action::Enable` is a request; the HAL's axis decides with its authority and the
  presence of the master, and the statusword shows only the state the drive reports.
- It is not the safety layer (ADR-0011). A HAL's safe stop acts on the drive on its own and reports back as Fault or
  QuickStopActive.
- A stop is never refused. This deviates from the public table, which writes every command with bit 7 clear:
  Disable voltage, Quick stop, Shutdown and Disable operation are decoded whatever bit 7 says. Switch on and Enable
  operation, which start or enable motion, still need bit 7 clear. The reset edge of bit 7 is a command of Fault
  only, where the drive is already off.
- T0 is the reset from any state (the node restarts); it asks the drive to switch off.
- A taken T15 only asks: the caller must check that the fault has cleared before it moves to SwitchOnDisabled.
- `AbortConnectionTrigger(0)` is "no action", as the public tables allow. Whether a HAL accepts it is the HAL's
  decision; a HAL that wants a stop on master loss must refuse it.
- T13 is a fault from every state but the fault states.
- T16 and T12 by `StopDone` depend on 0x605A: codes 5 and 6 keep QuickStopActive, so only T16 applies; the other
  codes leave it, so only T12 applies.
- Option codes for current or voltage limits (3, 4, 7, 8) are not in the table. A write of one is refused, never
  mapped to another stop. After a ramp the drive function is switched off, except in QuickStopActive when
  `QuickStopStays()`.
- The values come from the public state diagram as the public CANopen client libraries use it. The CiA 402
  specification itself was not obtained (ADR-0038).

Tests are in [tests/](tests/README.md); the hand mutants are `CO-01` to `CO-26` in
[`tools/mutants/canopen.txt`](../../../tools/mutants/canopen.txt).
