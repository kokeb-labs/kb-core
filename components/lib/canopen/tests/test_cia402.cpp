// The CiA 402 tables (cia402.hpp): controlword decoding over every 16-bit word against a plain
// bit-by-bit reference, every (state, trigger) pair against the transition list written out again
// here, the statusword of every state and flag combination, the option codes and the modes. The
// expected values are written from the public state diagram, not computed from the tables under
// test.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>

#include "kb/canopen/cia402.hpp"
#include "kb_test.hpp"

namespace co = kb::canopen;

namespace {

constexpr std::array<co::State, co::kStateCount> kStates{
    co::State::NotReadyToSwitchOn,  co::State::SwitchOnDisabled,
    co::State::ReadyToSwitchOn,     co::State::SwitchedOn,
    co::State::OperationEnabled,    co::State::QuickStopActive,
    co::State::FaultReactionActive, co::State::Fault};

constexpr std::array<co::Trigger, 13U> kTriggers{co::Trigger::None,
                                                 co::Trigger::Shutdown,
                                                 co::Trigger::SwitchOn,
                                                 co::Trigger::DisableVoltage,
                                                 co::Trigger::QuickStop,
                                                 co::Trigger::DisableOperation,
                                                 co::Trigger::EnableOperation,
                                                 co::Trigger::FaultReset,
                                                 co::Trigger::Reset,
                                                 co::Trigger::InitDone,
                                                 co::Trigger::FaultDetected,
                                                 co::Trigger::ReactionDone,
                                                 co::Trigger::StopDone};

constexpr bool Bit(uint16_t word, unsigned n) {
  return ((word >> n) & 1U) != 0U;
}

// The commands read bit by bit. Anything that stops or slows the motor (disable voltage, quick
// stop, shutdown, disable operation) is never refused: bit 7 does not matter to it. Only the
// commands that start or enable motion (switch on, enable operation) need bit 7 clear. The reset
// edge is a command of Fault only.
co::Trigger RefDecode(co::State state, uint16_t cw, uint16_t previous) {
  const bool edge = Bit(cw, 7U) && !Bit(previous, 7U);
  co::Trigger result = co::Trigger::None;
  if (edge && (state == co::State::Fault)) {
    result = co::Trigger::FaultReset;
  } else if (!Bit(cw, 1U)) {
    result = co::Trigger::DisableVoltage;
  } else if (!Bit(cw, 2U)) {
    result = co::Trigger::QuickStop;
  } else if (!Bit(cw, 0U)) {
    result = co::Trigger::Shutdown;
  } else if (Bit(cw, 3U)) {
    result = Bit(cw, 7U) ? co::Trigger::None : co::Trigger::EnableOperation;
  } else if (state == co::State::OperationEnabled) {
    result = co::Trigger::DisableOperation;
  } else {
    result = Bit(cw, 7U) ? co::Trigger::None : co::Trigger::SwitchOn;
  }
  return result;
}

struct Row {
  uint8_t id;
  co::State from;
  co::Trigger trigger;
  co::State to;
  co::Action action;
  bool needs_stay;  // only with a quick stop option that keeps QuickStopActive
  bool needs_leave; // only with an option that leaves it
};

using S = co::State;
using T = co::Trigger;
using A = co::Action;

// Transitions 1 to 16 with one from-state; T0 and T13 (any state) are added by Expected().
constexpr std::array<Row, 19U> kRows{{
    {1U, S::NotReadyToSwitchOn, T::InitDone, S::SwitchOnDisabled, A::None, false, false},
    {2U, S::SwitchOnDisabled, T::Shutdown, S::ReadyToSwitchOn, A::None, false, false},
    {3U, S::ReadyToSwitchOn, T::SwitchOn, S::SwitchedOn, A::Configure, false, false},
    {3U, S::ReadyToSwitchOn, T::EnableOperation, S::SwitchedOn, A::Configure, false, false},
    {4U, S::SwitchedOn, T::EnableOperation, S::OperationEnabled, A::Enable, false, false},
    {5U, S::OperationEnabled, T::DisableOperation, S::SwitchedOn, A::DisableOperation, false,
     false},
    {6U, S::SwitchedOn, T::Shutdown, S::ReadyToSwitchOn, A::None, false, false},
    {7U, S::ReadyToSwitchOn, T::QuickStop, S::SwitchOnDisabled, A::None, false, false},
    {7U, S::ReadyToSwitchOn, T::DisableVoltage, S::SwitchOnDisabled, A::None, false, false},
    {8U, S::OperationEnabled, T::Shutdown, S::ReadyToSwitchOn, A::Shutdown, false, false},
    {9U, S::OperationEnabled, T::DisableVoltage, S::SwitchOnDisabled, A::Disable, false, false},
    {10U, S::SwitchedOn, T::DisableVoltage, S::SwitchOnDisabled, A::None, false, false},
    {10U, S::SwitchedOn, T::QuickStop, S::SwitchOnDisabled, A::None, false, false},
    {11U, S::OperationEnabled, T::QuickStop, S::QuickStopActive, A::QuickStop, false, false},
    {12U, S::QuickStopActive, T::DisableVoltage, S::SwitchOnDisabled, A::Disable, false, false},
    {12U, S::QuickStopActive, T::StopDone, S::SwitchOnDisabled, A::Disable, false, true},
    {14U, S::FaultReactionActive, T::ReactionDone, S::Fault, A::Disable, false, false},
    {15U, S::Fault, T::FaultReset, S::SwitchOnDisabled, A::None, false, false},
    {16U, S::QuickStopActive, T::EnableOperation, S::OperationEnabled, A::Enable, true, false},
}};

constexpr int16_t kStays = 5;  // 0x605A: slow-down ramp, stay in QuickStopActive
constexpr int16_t kLeaves = 2; // 0x605A: quick-stop ramp, then SwitchOnDisabled

co::Step Expected(co::State state, co::Trigger trigger, bool stays) {
  co::Step step{};
  if (trigger == T::Reset) {
    step = co::Step{true, 0U, S::NotReadyToSwitchOn, A::Disable};
  } else if ((trigger == T::FaultDetected) && (state != S::FaultReactionActive) &&
             (state != S::Fault)) {
    step = co::Step{true, 13U, S::FaultReactionActive, A::FaultReaction};
  } else {
    for (const Row& r : kRows) {
      if ((r.from == state) && (r.trigger == trigger) && ((!r.needs_stay) || stays) &&
          ((!r.needs_leave) || (!stays))) {
        step = co::Step{true, r.id, r.to, r.action};
      }
    }
  }
  return step;
}

void CheckStep(const co::Step& got, const co::Step& want) {
  KB_CHECK_EQ(got.taken, want.taken);
  if (!want.taken) {
    KB_CHECK_EQ(got.transition, 0U);
    KB_CHECK_EQ(got.action, A::None);
  } else {
    KB_CHECK_EQ(got.transition, want.transition);
    KB_CHECK_EQ(got.to, want.to);
    KB_CHECK_EQ(got.action, want.action);
  }
}

constexpr uint16_t kAllFlags = 0x0E90U; // bits 4, 7, 9, 10 and 11

co::StatusFlags FlagsOf(unsigned bits) {
  co::StatusFlags f{};
  f.voltage_enabled = (bits & 1U) != 0U;
  f.warning = (bits & 2U) != 0U;
  f.remote = (bits & 4U) != 0U;
  f.target_reached = (bits & 8U) != 0U;
  f.internal_limit = (bits & 16U) != 0U;
  return f;
}

} // namespace

// The values a master and the client libraries use.
static_assert(co::kCwEnableOperation == 0x08U && co::kCwFaultReset == 0x80U &&
              co::kCwHalt == 0x100U);
static_assert(co::kSwVoltageEnabled == 0x10U && co::kSwWarning == 0x80U && co::kSwRemote == 0x200U);
static_assert(co::kSwTargetReached == 0x400U && co::kSwInternalLimit == 0x800U);
static_assert(co::kStateCount == 8U && co::kLastTransition == 16U);

KB_TEST("controlword: the standard words decode to their commands") {
  KB_CHECK_EQ(co::DecodeControlword(S::SwitchOnDisabled, 0x0006U, 0U), T::Shutdown);
  KB_CHECK_EQ(co::DecodeControlword(S::ReadyToSwitchOn, 0x0007U, 0U), T::SwitchOn);
  KB_CHECK_EQ(co::DecodeControlword(S::SwitchedOn, 0x000FU, 0U), T::EnableOperation);
  KB_CHECK_EQ(co::DecodeControlword(S::OperationEnabled, 0x0007U, 0U), T::DisableOperation);
  KB_CHECK_EQ(co::DecodeControlword(S::OperationEnabled, 0x0000U, 0U), T::DisableVoltage);
  KB_CHECK_EQ(co::DecodeControlword(S::OperationEnabled, 0x0002U, 0U), T::QuickStop);
  KB_CHECK_EQ(co::DecodeControlword(S::Fault, 0x0080U, 0U), T::FaultReset);
  // Bit 3 does not matter to Shutdown, bits 4 to 6 and 8 to 15 matter to nothing.
  KB_CHECK_EQ(co::DecodeControlword(S::SwitchedOn, 0x000EU, 0U), T::Shutdown);
  KB_CHECK_EQ(co::DecodeControlword(S::OperationEnabled, 0x0177U, 0U), T::DisableOperation);
}

KB_TEST("controlword: every 16-bit word and previous bit 7 agree with the bit-by-bit reference") {
  for (const co::State s : kStates) {
    for (uint32_t cw = 0U; cw <= 0xFFFFU; ++cw) {
      const uint16_t word = static_cast<uint16_t>(cw);
      const co::Trigger low = co::DecodeControlword(s, word, 0U);
      const co::Trigger high = co::DecodeControlword(s, word, 0x0080U);
      if ((low != RefDecode(s, word, 0U)) || (high != RefDecode(s, word, 0x0080U))) {
        KB_CHECK_EQ(cw, 0xFFFFFFFFU); // report the word
      }
    }
  }
}

KB_TEST("fault reset is the rising edge of bit 7 in Fault, nothing else") {
  KB_CHECK_EQ(co::DecodeControlword(S::Fault, 0x0080U, 0x0000U), T::FaultReset);
  KB_CHECK_EQ(co::DecodeControlword(S::Fault, 0x008FU, 0x0000U), T::FaultReset);
  KB_CHECK_EQ(co::DecodeControlword(S::Fault, 0x0080U, 0x0080U),
              T::DisableVoltage); // held: no edge
  KB_CHECK_EQ(co::DecodeControlword(S::Fault, 0x008FU, 0x0080U), T::None);
  KB_CHECK_EQ(co::DecodeControlword(S::Fault, 0x0000U, 0x0080U), T::DisableVoltage);
  KB_CHECK_EQ(co::DecodeControlword(S::Fault, 0x0006U, 0x0080U), T::Shutdown);
}

KB_TEST("a stop is never refused: bit 7 does not hide disable voltage or quick stop") {
  for (const co::State s : kStates) {
    if (s == S::Fault) {
      continue; // the drive is off; the reset edge has the word
    }
    for (const uint16_t previous : {uint16_t{0x0000U}, uint16_t{0x0080U}}) {
      KB_CHECK_EQ(co::DecodeControlword(s, 0x0080U, previous), T::DisableVoltage);
      KB_CHECK_EQ(co::DecodeControlword(s, 0x0084U, previous), T::DisableVoltage);
      KB_CHECK_EQ(co::DecodeControlword(s, 0x0082U, previous), T::QuickStop);
      KB_CHECK_EQ(co::DecodeControlword(s, 0x018AU, previous), T::QuickStop);
    }
  }
  // Shutdown and disable operation slow the motor, so they are not refused either; switch on and
  // enable operation start it and are.
  for (const uint16_t previous : {uint16_t{0x0000U}, uint16_t{0x0080U}}) {
    KB_CHECK_EQ(co::DecodeControlword(S::OperationEnabled, 0x0086U, previous), T::Shutdown);
    KB_CHECK_EQ(co::DecodeControlword(S::OperationEnabled, 0x008EU, previous), T::Shutdown);
    KB_CHECK_EQ(co::DecodeControlword(S::OperationEnabled, 0x0087U, previous), T::DisableOperation);
    KB_CHECK_EQ(co::DecodeControlword(S::SwitchedOn, 0x0087U, previous), T::None);
    KB_CHECK_EQ(co::DecodeControlword(S::SwitchedOn, 0x008FU, previous), T::None);
    KB_CHECK_EQ(co::DecodeControlword(S::QuickStopActive, 0x008FU, previous), T::None);
  }
  // From Operation enabled, a word with bit 7 set still reaches T9 and T11.
  KB_CHECK_EQ(co::Next(S::OperationEnabled,
                       co::DecodeControlword(S::OperationEnabled, 0x0080U, 0x0000U), kLeaves)
                  .transition,
              9U);
  KB_CHECK_EQ(co::Next(S::OperationEnabled,
                       co::DecodeControlword(S::OperationEnabled, 0x0082U, 0x0000U), kLeaves)
                  .transition,
              11U);
}

KB_TEST("halt is bit 8") {
  KB_CHECK(co::HaltRequested(0x0100U));
  KB_CHECK(co::HaltRequested(0xFFFFU));
  KB_CHECK(!co::HaltRequested(0x00FFU));
  KB_CHECK(!co::HaltRequested(0xFEFFU));
}

KB_TEST("transitions: every (state, trigger, option) pair gives the listed step and nothing else") {
  for (const co::State s : kStates) {
    for (const co::Trigger t : kTriggers) {
      CheckStep(co::Next(s, t, kStays), Expected(s, t, true));
      CheckStep(co::Next(s, t, kLeaves), Expected(s, t, false));
      if (!co::Next(s, t, kLeaves).taken) {
        KB_CHECK_EQ(co::Next(s, t, kLeaves).to, s);
      }
    }
  }
}

KB_TEST("transitions: all of 0 to 16 are reachable, and the ladder up, down and into a fault walks "
        "as drawn") {
  std::array<bool, 17U> seen{};
  for (const co::State s : kStates) {
    for (const co::Trigger t : kTriggers) {
      for (const int16_t option : {kStays, kLeaves}) {
        const co::Step step = co::Next(s, t, option);
        if (step.taken) {
          KB_REQUIRE(step.transition <= co::kLastTransition);
          seen[step.transition] = true;
        }
      }
    }
  }
  for (std::size_t i = 0U; i < seen.size(); ++i) {
    KB_CHECK(seen[i]);
  }

  // A master brings the drive up with 0x06, 0x07, 0x0F and takes it down with 0x07, 0x06, 0x00.
  co::State state = S::NotReadyToSwitchOn;
  uint16_t previous = 0U;
  const auto apply = [&](T trigger) {
    const co::Step step = co::Next(state, trigger, kLeaves);
    KB_CHECK(step.taken);
    state = step.to;
  };
  const auto command = [&](uint16_t cw) {
    apply(co::DecodeControlword(state, cw, previous));
    previous = cw;
  };
  apply(T::InitDone);
  KB_CHECK_EQ(state, S::SwitchOnDisabled);
  command(0x0006U);
  KB_CHECK_EQ(state, S::ReadyToSwitchOn);
  command(0x0007U);
  KB_CHECK_EQ(state, S::SwitchedOn);
  command(0x000FU);
  KB_CHECK_EQ(state, S::OperationEnabled);
  command(0x0002U); // quick stop
  KB_CHECK_EQ(state, S::QuickStopActive);
  apply(T::StopDone);
  KB_CHECK_EQ(state, S::SwitchOnDisabled);
  command(0x0006U);
  command(0x000FU); // switch on and enable operation in one word: T3 now, T4 on the next pass
  KB_CHECK_EQ(state, S::SwitchedOn);
  command(0x000FU);
  KB_CHECK_EQ(state, S::OperationEnabled);
  command(0x0007U); // disable operation
  KB_CHECK_EQ(state, S::SwitchedOn);
  command(0x0006U);
  KB_CHECK_EQ(state, S::ReadyToSwitchOn);
  command(0x0000U); // disable voltage
  KB_CHECK_EQ(state, S::SwitchOnDisabled);
  // A fault: T13, T14, then the reset edge, T15.
  command(0x0006U);
  command(0x0007U);
  command(0x000FU);
  apply(T::FaultDetected);
  KB_CHECK_EQ(state, S::FaultReactionActive);
  apply(T::ReactionDone);
  KB_CHECK_EQ(state, S::Fault);
  // directly
}

KB_TEST("a fault state takes no command except the reset edge, and a quick stop option decides T16 "
        "and T12") {
  KB_CHECK(!co::Next(S::Fault, T::EnableOperation, kLeaves).taken);
  KB_CHECK(!co::Next(S::FaultReactionActive, T::FaultReset, kLeaves).taken);
  KB_CHECK(!co::Next(S::Fault, T::FaultDetected, kLeaves).taken);
  KB_CHECK(!co::Next(S::FaultReactionActive, T::FaultDetected, kLeaves).taken);
  KB_CHECK_EQ(co::Next(S::Fault, T::FaultReset, kLeaves).to, S::SwitchOnDisabled);
  // 0x605A = 0 (no ramp) and 1 leave the state; 5 and 6 stay in it.
  for (const int16_t leave : {int16_t{0}, int16_t{1}, int16_t{2}}) {
    KB_CHECK(!co::Next(S::QuickStopActive, T::EnableOperation, leave).taken);
    KB_CHECK_EQ(co::Next(S::QuickStopActive, T::StopDone, leave).transition, 12U);
  }
  for (const int16_t stay : {int16_t{5}, int16_t{6}}) {
    KB_CHECK_EQ(co::Next(S::QuickStopActive, T::EnableOperation, stay).transition, 16U);
    KB_CHECK(!co::Next(S::QuickStopActive, T::StopDone, stay).taken);
  }
  // An unsupported or unknown option code never keeps the state.
  KB_CHECK(!co::Next(S::QuickStopActive, T::EnableOperation, 7).taken);
  KB_CHECK(!co::Next(S::QuickStopActive, T::EnableOperation, -1).taken);
}

KB_TEST("a value that is no state takes no transition and stays itself") {
  for (unsigned v = 8U; v < 256U; ++v) {
    const co::State bad = static_cast<co::State>(v);
    for (const co::Trigger t : kTriggers) {
      const co::Step step = co::Next(bad, t, kLeaves);
      KB_CHECK(!step.taken);
      KB_CHECK_EQ(step.to, bad);
    }
  }
}

KB_TEST("statusword: the state bits of every state, with and without each flag") {
  KB_CHECK_EQ(co::Statusword(S::NotReadyToSwitchOn, {}), 0x0000U);
  KB_CHECK_EQ(co::Statusword(S::SwitchOnDisabled, {}), 0x0040U);
  KB_CHECK_EQ(co::Statusword(S::ReadyToSwitchOn, {}), 0x0021U);
  KB_CHECK_EQ(co::Statusword(S::SwitchedOn, {}), 0x0023U);
  KB_CHECK_EQ(co::Statusword(S::OperationEnabled, {}), 0x0027U);
  KB_CHECK_EQ(co::Statusword(S::QuickStopActive, {}), 0x0007U);
  KB_CHECK_EQ(co::Statusword(S::FaultReactionActive, {}), 0x000FU);
  KB_CHECK_EQ(co::Statusword(S::Fault, {}), 0x0008U);

  for (const co::State s : kStates) {
    const uint16_t base = co::Statusword(s, {});
    const co::StatusFlags only[] = {{true, false, false, false, false},
                                    {false, true, false, false, false},
                                    {false, false, true, false, false},
                                    {false, false, false, true, false},
                                    {false, false, false, false, true}};
    const uint16_t bits[] = {0x0010U, 0x0080U, 0x0200U, 0x0400U, 0x0800U};
    for (std::size_t i = 0U; i < 5U; ++i) {
      KB_CHECK_EQ(co::Statusword(s, only[i]), static_cast<uint16_t>(base | bits[i]));
    }
    KB_CHECK_EQ(co::Statusword(s, FlagsOf(31U)), static_cast<uint16_t>(base | kAllFlags));
  }
}

KB_TEST(
    "statusword: a value that is no state reads as the not-ready bits, never an enabled drive") {
  for (unsigned v = 8U; v < 256U; ++v) {
    KB_CHECK_EQ(co::Statusword(static_cast<co::State>(v), {}), 0U);
  }
}

KB_TEST("statusword: a master reads back the state from every flag combination, and rejects bits "
        "that fit no state") {
  for (const co::State s : kStates) {
    for (unsigned flags = 0U; flags < 32U; ++flags) {
      const kb::Result<co::State> back = co::StateOfStatusword(co::Statusword(s, FlagsOf(flags)));
      KB_REQUIRE(back.IsOk());
      KB_CHECK_EQ(back.Value(), s);
    }
  }
  // Bit 5 (quick stop) is not looked at by the states that do not use it.
  KB_CHECK_EQ(co::StateOfStatusword(0x0028U).Value(), S::Fault);
  KB_CHECK_EQ(co::StateOfStatusword(0x0020U).Value(), S::NotReadyToSwitchOn);
  KB_CHECK_EQ(co::StateOfStatusword(0x002FU).Value(), S::FaultReactionActive);
  KB_CHECK_EQ(co::StateOfStatusword(0x0060U).Value(), S::SwitchOnDisabled);
  // x00x 0111 is a quick stop, x01x 0111 is operation enabled.
  KB_CHECK_EQ(co::StateOfStatusword(0x0007U).Value(), S::QuickStopActive);
  KB_CHECK_EQ(co::StateOfStatusword(0x0027U).Value(), S::OperationEnabled);
  for (const uint16_t bad :
       {uint16_t{0x0002U}, uint16_t{0x0004U}, uint16_t{0x0003U}, uint16_t{0x0005U},
        uint16_t{0x0006U}, uint16_t{0x0009U}, uint16_t{0x0041U}, uint16_t{0x0043U},
        uint16_t{0x0047U}, uint16_t{0x004FU}, uint16_t{0x0048U}, uint16_t{0x0001U},
        uint16_t{0x0022U}, uint16_t{0x0025U}}) {
    const kb::Result<co::State> r = co::StateOfStatusword(bad);
    KB_CHECK(!r.IsOk());
    KB_CHECK_EQ(r.Error(), kb::Status::InvalidArgument);
  }
}

KB_TEST("option codes: each supported code gives its stop, each other code is refused") {
  struct Want {
    co::OptionObject object;
    int16_t code;
    co::StopKind kind;
  };
  const Want supported[] = {
      {co::OptionObject::QuickStop, 0, co::StopKind::Coast},
      {co::OptionObject::QuickStop, 1, co::StopKind::SlowRamp},
      {co::OptionObject::QuickStop, 2, co::StopKind::QuickRamp},
      {co::OptionObject::QuickStop, 5, co::StopKind::SlowRamp},
      {co::OptionObject::QuickStop, 6, co::StopKind::QuickRamp},
      {co::OptionObject::Shutdown, 0, co::StopKind::Coast},
      {co::OptionObject::Shutdown, 1, co::StopKind::SlowRamp},
      {co::OptionObject::DisableOperation, 0, co::StopKind::Coast},
      {co::OptionObject::DisableOperation, 1, co::StopKind::SlowRamp},
      {co::OptionObject::Halt, 1, co::StopKind::SlowRamp},
      {co::OptionObject::Halt, 2, co::StopKind::QuickRamp},
      {co::OptionObject::FaultReaction, 0, co::StopKind::Coast},
      {co::OptionObject::FaultReaction, 1, co::StopKind::SlowRamp},
      {co::OptionObject::FaultReaction, 2, co::StopKind::QuickRamp},
  };
  const co::OptionObject objects[] = {co::OptionObject::QuickStop, co::OptionObject::Shutdown,
                                      co::OptionObject::DisableOperation, co::OptionObject::Halt,
                                      co::OptionObject::FaultReaction};
  std::size_t accepted = 0U;
  for (const co::OptionObject object : objects) {
    for (int16_t code = -3; code <= 10; ++code) {
      const kb::Result<co::StopKind> r = co::StopKindFor(object, code);
      bool listed = false;
      for (const Want& w : supported) {
        if ((w.object == object) && (w.code == code)) {
          listed = true;
          KB_REQUIRE(r.IsOk());
          KB_CHECK_EQ(r.Value(), w.kind);
        }
      }
      if (!listed) {
        KB_CHECK(!r.IsOk());
        KB_CHECK_EQ(r.Error(), kb::Status::OutOfRange);
      } else {
        ++accepted;
      }
    }
  }
  KB_CHECK_EQ(accepted, std::size(supported));
  KB_CHECK(!co::StopKindFor(co::OptionObject::QuickStop, -32768).IsOk());
  KB_CHECK(!co::StopKindFor(co::OptionObject::QuickStop, 32767).IsOk());
}

KB_TEST("a refused or unreadable option code still stops: Coast") {
  KB_CHECK_EQ(co::StopKindOrCoast(co::OptionObject::QuickStop, 2), co::StopKind::QuickRamp);
  KB_CHECK_EQ(co::StopKindOrCoast(co::OptionObject::FaultReaction, 1), co::StopKind::SlowRamp);
  KB_CHECK_EQ(co::StopKindOrCoast(co::OptionObject::QuickStop, 7), co::StopKind::Coast);
  KB_CHECK_EQ(co::StopKindOrCoast(co::OptionObject::FaultReaction, -1), co::StopKind::Coast);
  KB_CHECK_EQ(co::StopKindOrCoast(co::OptionObject::Halt, 0), co::StopKind::Coast);
}

KB_TEST("quick stop stays only for the stay codes; the slow and quick ramps are told apart") {
  for (int16_t code = -2; code <= 9; ++code) {
    const bool want = (code == 5) || (code == 6);
    KB_CHECK_EQ(co::QuickStopStays(code), want);
  }
  KB_CHECK(co::StopKindFor(co::OptionObject::QuickStop, 1).Value() !=
           co::StopKindFor(co::OptionObject::QuickStop, 2).Value());
  KB_CHECK(co::StopKindFor(co::OptionObject::Halt, 1).Value() !=
           co::StopKindFor(co::OptionObject::Halt, 2).Value());
}

KB_TEST("abort connection (0x6007): none, fault, disable voltage, quick stop; other codes are "
        "refused") {
  KB_CHECK_EQ(co::AbortConnectionTrigger(0).Value(), T::None);
  KB_CHECK_EQ(co::AbortConnectionTrigger(1).Value(), T::FaultDetected);
  KB_CHECK_EQ(co::AbortConnectionTrigger(2).Value(), T::DisableVoltage);
  KB_CHECK_EQ(co::AbortConnectionTrigger(3).Value(), T::QuickStop);
  for (const int16_t bad : {int16_t{-1}, int16_t{4}, int16_t{5}, int16_t{255}}) {
    KB_CHECK(!co::AbortConnectionTrigger(bad).IsOk());
    KB_CHECK_EQ(co::AbortConnectionTrigger(bad).Error(), kb::Status::OutOfRange);
  }
}

KB_TEST("modes: the supported-modes bitmap has one bit per mode, bit n-1 for mode n") {
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::None), 0U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::ProfilePosition), 0x001U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::Velocity), 0x002U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::ProfileVelocity), 0x004U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::TorqueProfile), 0x008U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::Homing), 0x020U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::InterpolatedPosition), 0x040U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::CyclicSyncPosition), 0x080U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::CyclicSyncVelocity), 0x100U);
  KB_CHECK_EQ(co::SupportedModesBit(co::Mode::CyclicSyncTorque), 0x200U);
  KB_CHECK_EQ(co::SupportedModesBit(static_cast<co::Mode>(5)), 0U);
  KB_CHECK_EQ(co::SupportedModesBit(static_cast<co::Mode>(11)), 0U);
  KB_CHECK_EQ(co::SupportedModesBit(static_cast<co::Mode>(-1)), 0U);
}

KB_TEST("modes: 0 and 1 to 4 and 6 to 10 are known values, others are not") {
  for (int v = -128; v <= 127; ++v) {
    const bool want = (v == 0) || ((v >= 1) && (v <= 4)) || ((v >= 6) && (v <= 10));
    KB_CHECK_EQ(co::IsKnownMode(static_cast<int8_t>(v)), want);
  }
}
