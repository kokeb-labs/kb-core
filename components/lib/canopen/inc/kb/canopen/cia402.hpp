/**
 * @file cia402.hpp
 * @brief The CiA 402 drive state machine as pure `constexpr` tables (ADR-0038 point 6): states,
 * controlword decoding, transitions 0 to 16, the statusword of an applied state, option codes and
 * operation modes.
 *
 * Nothing here talks to a stack or to hardware. The caller (the node's owner context) decodes the
 * controlword, asks Next() for the transition, has the drive do the Action, and reports the state
 * the drive actually reached: Statusword() encodes that applied state, never the requested one. The
 * table is not the safety layer (ADR-0011); it never enables a drive by itself.
 *
 * Sources: the public CiA 402 state diagram, as the public CANopen client libraries use it (the
 * masks and transition numbers below). Where a value is not in the public sources it is not in this
 * file.
 *
 * Cost: every function is a short loop over a table of at most 21 rows; no heap, no lock, no state
 * of its own.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 The kb-core authors
 */
#ifndef KB_CANOPEN_CIA402_HPP
#define KB_CANOPEN_CIA402_HPP

#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/utils/result.hpp"

namespace kb::canopen {

// ---- States ----

/** @brief The device states of the CiA 402 state diagram. */
enum class State : uint8_t {
  NotReadyToSwitchOn,
  SwitchOnDisabled,
  ReadyToSwitchOn,
  SwitchedOn,
  OperationEnabled,
  QuickStopActive,
  FaultReactionActive,
  Fault,
};

/** @brief The number of states. */
inline constexpr std::size_t kStateCount = 8U;

// ---- Controlword (0x6040) ----

inline constexpr uint16_t kCwEnableOperation = 0x0008U;
inline constexpr uint16_t kCwFaultReset = 0x0080U;
inline constexpr uint16_t kCwHalt = 0x0100U;

/**
 * @brief What can move the state machine: the commands a controlword carries, and the events the
 * drive itself raises. `None` is "nothing to do".
 */
enum class Trigger : uint8_t {
  None,
  // Commands (controlword bits 0 to 3 and 7).
  Shutdown,
  SwitchOn,
  DisableVoltage,
  QuickStop,
  DisableOperation,
  EnableOperation,
  FaultReset, ///< Bit 7 going from 0 to 1.
  // Internal events.
  Reset,         ///< T0: the node starts or restarts.
  InitDone,      ///< T1: initialisation finished.
  FaultDetected, ///< T13: a fault, or the abort-connection reaction (0x6007).
  ReactionDone,  ///< T14: the fault reaction has finished.
  StopDone,      ///< T12: the quick stop has finished (option codes that leave the state).
};

namespace detail {

/**
 * @brief A command is the bits under `mask` equal to `value`. 0x07 is Switch on, and Disable
 * operation while operation is enabled (DecodeControlword()). Disable voltage and Quick stop are
 * not here: they ignore bit 7 (see below).
 */
struct CommandPattern {
  uint16_t mask;
  uint16_t value;
  Trigger trigger;
};

inline constexpr std::array<CommandPattern, 3U> kCommandPatterns{{
    {0x0087U, 0x0006U, Trigger::Shutdown},        // 0xxx x110 with bit 7 clear
    {0x008FU, 0x0007U, Trigger::SwitchOn},        // 0xxx 0111
    {0x008FU, 0x000FU, Trigger::EnableOperation}, // 0xxx 1111
}};

} // namespace detail

/**
 * @brief The command in a controlword.
 *
 * A stop is never refused: Disable voltage (bit 1 clear) and Quick stop (bit 1 set, bit 2 clear)
 * are decoded whatever bit 7 says. Fault reset is the rising edge of bit 7 (`previous` is the
 * controlword before this one); only in Fault, where the drive is already off, does it come before
 * the stops, so that 0x0080 can reset a fault. The pattern 0x07 is Switch on, except in
 * OperationEnabled, where it is Disable operation. Any other pattern is `None`.
 */
[[nodiscard]] constexpr Trigger DecodeControlword(State state, uint16_t controlword,
                                                  uint16_t previous) noexcept {
  const bool edge = ((controlword & kCwFaultReset) != 0U) && ((previous & kCwFaultReset) == 0U);
  Trigger result = Trigger::None;
  if (edge && (state == State::Fault)) {
    result = Trigger::FaultReset;
  } else if ((controlword & 0x0002U) == 0U) {
    result = Trigger::DisableVoltage;
  } else if ((controlword & 0x0004U) == 0U) {
    result = Trigger::QuickStop;
  } else if (edge) {
    result = Trigger::FaultReset;
  } else {
    for (const detail::CommandPattern& p : detail::kCommandPatterns) {
      if ((controlword & p.mask) == p.value) {
        result = p.trigger;
      }
    }
    if ((result == Trigger::SwitchOn) && (state == State::OperationEnabled)) {
      result = Trigger::DisableOperation;
    }
  }
  return result;
}

/** @brief Controlword bit 8: halt the axis (the profile's halt reaction, option 0x605D). */
[[nodiscard]] constexpr bool HaltRequested(uint16_t controlword) noexcept {
  return (controlword & kCwHalt) != 0U;
}

// ---- Option codes ----

/**
 * @brief How the drive stops; the axis (the HAL) decides the ramp values and the current. After a
 * ramp the drive function is switched off, except in QuickStopActive when `QuickStopStays()`.
 */
enum class StopKind : uint8_t {
  Coast,     ///< Switch the drive function off at once.
  SlowRamp,  ///< Ramp down on the slow-down ramp (0x6084).
  QuickRamp, ///< Ramp down on the quick-stop ramp (0x6085).
};

/** @brief The objects that select a stop reaction: 0x605A to 0x605E in this order. */
enum class OptionObject : uint8_t {
  QuickStop,        ///< 0x605A, used by T11.
  Shutdown,         ///< 0x605B, used by T8.
  DisableOperation, ///< 0x605C, used by T5.
  Halt,             ///< 0x605D, used by controlword bit 8.
  FaultReaction,    ///< 0x605E, used by T13.
};

namespace detail {

struct OptionRow {
  OptionObject object;
  int16_t code;
  StopKind kind;
};

// The codes this table supports. The current-limit and voltage-limit codes (3, 4, 7, 8) are left
// out until a drive needs them: a write of one is refused (OutOfRange), never silently mapped to
// another stop.
inline constexpr std::array<OptionRow, 14U> kOptionRows{{
    {OptionObject::QuickStop, 0, StopKind::Coast},
    {OptionObject::QuickStop, 1, StopKind::SlowRamp},
    {OptionObject::QuickStop, 2, StopKind::QuickRamp},
    {OptionObject::QuickStop, 5, StopKind::SlowRamp},
    {OptionObject::QuickStop, 6, StopKind::QuickRamp},
    {OptionObject::Shutdown, 0, StopKind::Coast},
    {OptionObject::Shutdown, 1, StopKind::SlowRamp},
    {OptionObject::DisableOperation, 0, StopKind::Coast},
    {OptionObject::DisableOperation, 1, StopKind::SlowRamp},
    {OptionObject::Halt, 1, StopKind::SlowRamp},
    {OptionObject::Halt, 2, StopKind::QuickRamp},
    {OptionObject::FaultReaction, 0, StopKind::Coast},
    {OptionObject::FaultReaction, 1, StopKind::SlowRamp},
    {OptionObject::FaultReaction, 2, StopKind::QuickRamp},
}};

} // namespace detail

/** @brief The stop a written option code selects, or `OutOfRange` for a code the table does not
 * support. */
[[nodiscard]] constexpr kb::Result<StopKind> StopKindFor(OptionObject object,
                                                         int16_t code) noexcept {
  kb::Result<StopKind> result = kb::Result<StopKind>::Failure(kb::Status::OutOfRange);
  for (const detail::OptionRow& row : detail::kOptionRows) {
    if ((row.object == object) && (row.code == code)) {
      result = kb::Result<StopKind>::Success(row.kind);
    }
  }
  return result;
}

/**
 * @brief The stop to run for an Action: the written option code's stop, or Coast when the code is
 * refused or unreadable. A stop never fails to stop.
 */
[[nodiscard]] constexpr StopKind StopKindOrCoast(OptionObject object, int16_t code) noexcept {
  return StopKindFor(object, code).ValueOr(StopKind::Coast);
}

/** @brief True when quick stop option 0x605A keeps the state QuickStopActive after the stop (codes
 * 5 and 6; 7 and 8 are not supported). */
[[nodiscard]] constexpr bool QuickStopStays(int16_t quick_stop_option) noexcept {
  return StopKindFor(OptionObject::QuickStop, quick_stop_option).IsOk() && (quick_stop_option >= 5);
}

/**
 * @brief What the node does when the master is lost (0x6007), as the trigger it raises.
 *
 * Code 0 is "no action" (`Trigger::None`): the public tables allow it, but a HAL that wants the
 * drive stopped on master loss must not accept it. Whether the HAL does is its own decision.
 */
[[nodiscard]] constexpr kb::Result<Trigger> AbortConnectionTrigger(int16_t code) noexcept {
  kb::Result<Trigger> result = kb::Result<Trigger>::Failure(kb::Status::OutOfRange);
  switch (code) {
  case 0:
    result = kb::Result<Trigger>::Success(Trigger::None);
    break;
  case 1:
    result = kb::Result<Trigger>::Success(Trigger::FaultDetected);
    break;
  case 2:
    result = kb::Result<Trigger>::Success(Trigger::DisableVoltage);
    break;
  case 3:
    result = kb::Result<Trigger>::Success(Trigger::QuickStop);
    break;
  default:
    break;
  }
  return result;
}

// ---- Transitions ----

/** @brief What the drive has to do for a transition. The stop reactions are chosen by the option
 * objects. */
enum class Action : uint8_t {
  None,
  Configure,        ///< T3: validate the parameters and push them to the drive.
  Enable,           ///< T4, T16: switch the drive function on (the axis decides; it may refuse).
  Disable,          ///< T0, T9, T12, T14: switch the drive function off at once.
  Shutdown,         ///< T8: stop as 0x605B says.
  DisableOperation, ///< T5: stop as 0x605C says.
  QuickStop,        ///< T11: stop as 0x605A says.
  FaultReaction,    ///< T13: stop as 0x605E says.
};

namespace detail {

[[nodiscard]] constexpr uint8_t Bit(State s) noexcept {
  return static_cast<uint8_t>(1U << static_cast<unsigned>(s));
}

inline constexpr uint8_t kAllStates = 0xFFU;

/** @brief A condition on quick stop option 0x605A that a row needs. */
enum class Guard : uint8_t {
  Always,
  QuickStopStays,  ///< T16: only when the option keeps QuickStopActive.
  QuickStopLeaves, ///< T12 by StopDone: only when it does not.
};

struct Transition {
  uint8_t id;
  uint8_t from; ///< A set of states, one bit each.
  Trigger trigger;
  State to;
  Action action;
  Guard guard;
};

// Transitions 0 to 16. A transition with two triggers has two rows (T3, T7, T10, T12). T0 is the
// reset from any state, because the node can restart anywhere: it disables the drive, so a reset
// from OperationEnabled never leaves it driving. T13 is a fault from every state that is not
// already in the fault reaction.
inline constexpr uint8_t kBeforeFault = static_cast<uint8_t>(
    kAllStates & static_cast<uint8_t>(~(Bit(State::FaultReactionActive) | Bit(State::Fault))));

inline constexpr std::array<Transition, 21U> kTransitions{{
    {0U, kAllStates, Trigger::Reset, State::NotReadyToSwitchOn, Action::Disable, Guard::Always},
    {1U, Bit(State::NotReadyToSwitchOn), Trigger::InitDone, State::SwitchOnDisabled, Action::None,
     Guard::Always},
    {2U, Bit(State::SwitchOnDisabled), Trigger::Shutdown, State::ReadyToSwitchOn, Action::None,
     Guard::Always},
    {3U, Bit(State::ReadyToSwitchOn), Trigger::SwitchOn, State::SwitchedOn, Action::Configure,
     Guard::Always},
    {3U, Bit(State::ReadyToSwitchOn), Trigger::EnableOperation, State::SwitchedOn,
     Action::Configure, Guard::Always},
    {4U, Bit(State::SwitchedOn), Trigger::EnableOperation, State::OperationEnabled, Action::Enable,
     Guard::Always},
    {5U, Bit(State::OperationEnabled), Trigger::DisableOperation, State::SwitchedOn,
     Action::DisableOperation, Guard::Always},
    {6U, Bit(State::SwitchedOn), Trigger::Shutdown, State::ReadyToSwitchOn, Action::None,
     Guard::Always},
    {7U, Bit(State::ReadyToSwitchOn), Trigger::QuickStop, State::SwitchOnDisabled, Action::None,
     Guard::Always},
    {7U, Bit(State::ReadyToSwitchOn), Trigger::DisableVoltage, State::SwitchOnDisabled,
     Action::None, Guard::Always},
    {8U, Bit(State::OperationEnabled), Trigger::Shutdown, State::ReadyToSwitchOn, Action::Shutdown,
     Guard::Always},
    {9U, Bit(State::OperationEnabled), Trigger::DisableVoltage, State::SwitchOnDisabled,
     Action::Disable, Guard::Always},
    {10U, Bit(State::SwitchedOn), Trigger::DisableVoltage, State::SwitchOnDisabled, Action::None,
     Guard::Always},
    {10U, Bit(State::SwitchedOn), Trigger::QuickStop, State::SwitchOnDisabled, Action::None,
     Guard::Always},
    {11U, Bit(State::OperationEnabled), Trigger::QuickStop, State::QuickStopActive,
     Action::QuickStop, Guard::Always},
    {12U, Bit(State::QuickStopActive), Trigger::DisableVoltage, State::SwitchOnDisabled,
     Action::Disable, Guard::Always},
    {12U, Bit(State::QuickStopActive), Trigger::StopDone, State::SwitchOnDisabled, Action::Disable,
     Guard::QuickStopLeaves},
    {13U, kBeforeFault, Trigger::FaultDetected, State::FaultReactionActive, Action::FaultReaction,
     Guard::Always},
    {14U, Bit(State::FaultReactionActive), Trigger::ReactionDone, State::Fault, Action::Disable,
     Guard::Always},
    {15U, Bit(State::Fault), Trigger::FaultReset, State::SwitchOnDisabled, Action::None,
     Guard::Always},
    {16U, Bit(State::QuickStopActive), Trigger::EnableOperation, State::OperationEnabled,
     Action::Enable, Guard::QuickStopStays},
}};

} // namespace detail

/** @brief The highest transition number. */
inline constexpr uint8_t kLastTransition = 16U;

/** @brief The result of Next(): whether a transition applies, which, where to and what the drive
 * must do. */
struct Step {
  bool taken{false};
  uint8_t transition{0U};
  State to{State::NotReadyToSwitchOn};
  Action action{Action::None};
};

/**
 * @brief The transition `trigger` causes in `state`, if any. A taken T15 (fault reset) only asks:
 * the caller must still check that the fault has cleared before it moves to SwitchOnDisabled.
 *
 * Two rows depend on the quick stop option (0x605A): T16 (Enable operation in QuickStopActive)
 * applies only when the option keeps the state (`QuickStopStays`), and T12 by StopDone only when it
 * does not.
 */
[[nodiscard]] constexpr Step Next(State state, Trigger trigger,
                                  int16_t quick_stop_option) noexcept {
  Step step{};
  step.to = state;
  const bool stays = QuickStopStays(quick_stop_option);
  for (const detail::Transition& row : detail::kTransitions) {
    const bool state_matches = (row.from & detail::Bit(state)) != 0U;
    const bool option_allows = (row.guard == detail::Guard::Always) ||
                               ((row.guard == detail::Guard::QuickStopStays) == stays);
    if (state_matches && (row.trigger == trigger) && option_allows) {
      step.taken = true;
      step.transition = row.id;
      step.to = row.to;
      step.action = row.action;
    }
  }
  return step;
}

// ---- Statusword (0x6041) ----

inline constexpr uint16_t kSwVoltageEnabled = 0x0010U;
inline constexpr uint16_t kSwWarning = 0x0080U;
inline constexpr uint16_t kSwRemote = 0x0200U;
inline constexpr uint16_t kSwTargetReached = 0x0400U;
inline constexpr uint16_t kSwInternalLimit = 0x0800U;

namespace detail {

/** @brief A state is the bits under `mask` equal to `value`; `value` is also the statusword's state
 * bits. */
struct StatePattern {
  State state;
  uint16_t mask;
  uint16_t value;
};

inline constexpr std::array<StatePattern, kStateCount> kStatePatterns{{
    {State::NotReadyToSwitchOn, 0x004FU, 0x0000U},  // x0xx 0000
    {State::SwitchOnDisabled, 0x004FU, 0x0040U},    // x1xx 0000
    {State::ReadyToSwitchOn, 0x006FU, 0x0021U},     // x01x 0001
    {State::SwitchedOn, 0x006FU, 0x0023U},          // x01x 0011
    {State::OperationEnabled, 0x006FU, 0x0027U},    // x01x 0111
    {State::QuickStopActive, 0x006FU, 0x0007U},     // x00x 0111
    {State::FaultReactionActive, 0x004FU, 0x000FU}, // x0xx 1111
    {State::Fault, 0x004FU, 0x0008U},               // x0xx 1000
}};

} // namespace detail

/** @brief What the drive reports besides its state: the bits taken from its observation. */
struct StatusFlags {
  bool voltage_enabled{false};
  bool warning{false};
  bool remote{false};
  bool target_reached{false};
  bool internal_limit{false};
};

/**
 * @brief The statusword for the state the drive has applied, with the observed flags. A value that
 * is no State gives the NotReadyToSwitchOn bits (0), never a state that looks enabled.
 */
[[nodiscard]] constexpr uint16_t Statusword(State applied, const StatusFlags& flags) noexcept {
  uint16_t word = 0U;
  for (const detail::StatePattern& p : detail::kStatePatterns) {
    if (p.state == applied) {
      word = p.value;
    }
  }
  word = static_cast<uint16_t>(word | (flags.voltage_enabled ? kSwVoltageEnabled : 0U));
  word = static_cast<uint16_t>(word | (flags.warning ? kSwWarning : 0U));
  word = static_cast<uint16_t>(word | (flags.remote ? kSwRemote : 0U));
  word = static_cast<uint16_t>(word | (flags.target_reached ? kSwTargetReached : 0U));
  word = static_cast<uint16_t>(word | (flags.internal_limit ? kSwInternalLimit : 0U));
  return word;
}

/** @brief The state a statusword shows (a master's view), or `InvalidArgument` for bits that fit no
 * state. */
[[nodiscard]] constexpr kb::Result<State> StateOfStatusword(uint16_t statusword) noexcept {
  kb::Result<State> result = kb::Result<State>::Failure(kb::Status::InvalidArgument);
  for (const detail::StatePattern& p : detail::kStatePatterns) {
    if ((statusword & p.mask) == p.value) {
      result = kb::Result<State>::Success(p.state);
    }
  }
  return result;
}

// ---- Modes of operation (0x6060, 0x6061, 0x6502) ----

/** @brief The values of the modes-of-operation objects. */
enum class Mode : int8_t {
  None = 0,
  ProfilePosition = 1,
  Velocity = 2,
  ProfileVelocity = 3,
  TorqueProfile = 4,
  Homing = 6,
  InterpolatedPosition = 7,
  CyclicSyncPosition = 8,
  CyclicSyncVelocity = 9,
  CyclicSyncTorque = 10,
};

/** @brief True when `value` is one of the modes above (the check for a write to 0x6060). */
[[nodiscard]] constexpr bool IsKnownMode(int8_t value) noexcept {
  return (value >= 0) && (value <= 10) && (value != 5);
}

/** @brief The bit of a mode in the supported-drive-modes object 0x6502 (bit n-1 for mode n), 0 for
 * no mode. */
[[nodiscard]] constexpr uint32_t SupportedModesBit(Mode mode) noexcept {
  const int8_t value = static_cast<int8_t>(mode);
  uint32_t bit = 0U;
  if (IsKnownMode(value) && (value != 0)) {
    bit = 1U << static_cast<unsigned>(value - 1);
  }
  return bit;
}

} // namespace kb::canopen

#endif // KB_CANOPEN_CIA402_HPP
