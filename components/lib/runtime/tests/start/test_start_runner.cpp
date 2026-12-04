// The part table and the start runner (part_table.hpp, start_runner.hpp): the first step, one
// probe per step round-robin, the B3 regression (a part that goes Faulted while serving is probed
// again from scratch: BeginProbe() and real Probe() calls, never a cached answer, with a back-off
// that doubles to its ceiling and never gives up), a probe that only answers Busy still ends at its
// budget, a lost dependency blocks a part, and the presence mappings. Review 2 B2: the budget is
// charged per turn a part gets, so several parts probing at once all start. Review 2 m5: a failed
// probe that reports Ok shows Faulted. Review 2 m6: a part outside the table is NotFitted.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>

#include "kb_test.hpp"
#include "start/start_test_table.hpp"

using namespace start_test;

namespace {

// Steps the runner until every fitted part of Owner0 serves (three steps: bus, chip, sensor).
void Settle(Runner& runner, FakeTargets& targets) noexcept {
  for (uint64_t t = 0U; t < 3U; ++t) {
    runner.Step(Ms(t), ViewOf(runner), targets);
  }
}

} // namespace

KB_TEST("table: rows, domains and counts come from the HAL's table only") {
  static_assert(rt::kPartCountOf<Table> == kPartCount);
  static_assert(rt::kContextCountOf<Table> == 4U);
  static_assert(rt::kDomainCountOf<Table> == 2U);
  static_assert(rt::DomainOf<Table>(Part::Chip) == Dom::D0);
  static_assert(rt::DomainOf<Table>(Part::Remote) == Dom::D1);
  KB_CHECK_EQ(rt::RowOf(kb_test::Rt(Part::Sensor)), 5U);
}

KB_TEST("runner: the first step probes what it can; unfitted parts stay NotFitted for ever") {
  Runner runner{};
  FakeTargets targets{};
  runner.Step(Ms(0U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Bus) == rt::RunState::Serving);
  KB_CHECK(runner.State(Part::Chip) == rt::RunState::Blocked); // the bus was not usable yet
  KB_CHECK(runner.State(Part::Spare) == rt::RunState::NotFitted);
  KB_CHECK(runner.Rows()[Row(Part::Chip)].presence == kb::Presence::Blocked);
  KB_CHECK(runner.Rows()[Row(Part::Chip)].cause == kb::Status::NotReady);
  KB_CHECK_EQ(runner.Rows()[Row(Part::Chip)].detail, 0U);
  KB_CHECK(runner.Rows()[Row(Part::Remote)].presence == kb::Presence::NotFitted); // not its part
  KB_CHECK(runner.Rows()[Row(Part::Remote)].cause == kb::Status::Ok);
  KB_CHECK_EQ(runner.Rows()[Row(Part::Remote)].detail, 0U);
  Settle(runner, targets);
  KB_CHECK(runner.State(Part::Chip) == rt::RunState::Serving);
  KB_CHECK(runner.State(Part::Sensor) == rt::RunState::Serving);
  KB_CHECK_EQ(targets.begins[Row(Part::Spare)], 0U);
  KB_CHECK_EQ(targets.probes[Row(Part::Spare)], 0U);
  KB_CHECK_EQ(targets.probes[Row(Part::Region)], 0U); // fatal: checked at start, never probed
  KB_CHECK_EQ(targets.probes[Row(Part::Remote)], 0U); // another context's part
}

KB_TEST("B3: a part that goes Faulted is probed again from scratch, backing off 100, 200, 400") {
  Runner runner{};
  FakeTargets targets{};
  Settle(runner, targets);
  KB_CHECK_EQ(targets.begins[Row(Part::Chip)], 1U);
  targets.live[Row(Part::Chip)] = kb::Presence::Faulted;
  targets.answer[Row(Part::Chip)] = rt::MakeProbeStep(rt::ProbeState::Failed, kb::Status::NoDevice);
  runner.Step(Ms(10U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Chip) == rt::RunState::Backoff);
  KB_CHECK(runner.Rows()[Row(Part::Chip)].presence == kb::Presence::Faulted);
  KB_CHECK(runner.Rows()[Row(Part::Chip)].cause == kb::Status::Fault);
  KB_CHECK_EQ(runner.Rows()[Row(Part::Chip)].detail, 0U);
  runner.Step(Ms(109U), ViewOf(runner), targets);
  KB_CHECK_EQ(targets.begins[Row(Part::Chip)], 1U); // still waiting
  // Each wait ends in a new attempt: BeginProbe() and a real Probe() call (the old handler kept a
  // probe cursor and answered from it, so it never asked the chip again).
  const uint64_t attempts_at[] = {110U, 310U, 710U, 1110U};
  uint32_t n = 1U;
  for (const uint64_t at : attempts_at) {
    runner.Step(Ms(at - 1U), ViewOf(runner), targets);
    KB_CHECK_EQ(targets.begins[Row(Part::Chip)], n);
    runner.Step(Ms(at), ViewOf(runner), targets);
    ++n;
    KB_CHECK_EQ(targets.begins[Row(Part::Chip)], n);
    KB_CHECK_EQ(targets.probes[Row(Part::Chip)], n);
    KB_CHECK(runner.State(Part::Chip) == rt::RunState::Backoff);
    KB_CHECK(runner.Rows()[Row(Part::Chip)].presence == kb::Presence::Absent);
  }
  // The chip comes back: the next attempt finds it, and the back-off starts again at 100.
  targets.live[Row(Part::Chip)] = kb::Presence::Ok;
  targets.answer[Row(Part::Chip)] = rt::MakeProbeStep(rt::ProbeState::Ready);
  runner.Step(Ms(1510U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Chip) == rt::RunState::Serving);
  KB_CHECK(runner.Rows()[Row(Part::Chip)].presence == kb::Presence::Ok);
  targets.live[Row(Part::Chip)] = kb::Presence::Absent;
  runner.Step(Ms(1600U), ViewOf(runner), targets);
  KB_CHECK(runner.Rows()[Row(Part::Chip)].presence == kb::Presence::Absent);
  runner.Step(Ms(1699U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Chip) == rt::RunState::Backoff);
  targets.live[Row(Part::Chip)] = kb::Presence::Ok;
  runner.Step(Ms(1700U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Chip) == rt::RunState::Serving);
}

KB_TEST("runner: a probe that only answers Busy is retried and still ends at its budget") {
  Runner runner{};
  FakeTargets targets{};
  targets.answer[Row(Part::Bus)] = rt::MakeProbeStep(rt::ProbeState::Failed, kb::Status::Busy);
  for (uint64_t t = 0U; t < 10U; ++t) {
    runner.Step(Ms(t), ViewOf(runner), targets);
    KB_CHECK(runner.State(Part::Bus) == rt::RunState::Probing);
  }
  KB_CHECK_EQ(targets.probes[Row(Part::Bus)], 10U);
  KB_CHECK_EQ(targets.begins[Row(Part::Bus)], 1U); // one attempt
  runner.Step(Ms(10U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Bus) == rt::RunState::Backoff);
  KB_CHECK(runner.Rows()[Row(Part::Bus)].presence == kb::Presence::Absent);
  KB_CHECK(runner.Rows()[Row(Part::Bus)].cause == kb::Status::Timeout);
  KB_CHECK_EQ(targets.probes[Row(Part::Bus)], 10U);
}

KB_TEST(
    "review 2 m5: a failed probe that reports Ok is shown Faulted, cause Fault, never Probing") {
  Runner runner{};
  FakeTargets targets{};
  targets.answer[Row(Part::Bus)] = rt::MakeProbeStep(rt::ProbeState::Failed, kb::Status::Ok, 4U);
  runner.Step(Ms(0U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Bus) == rt::RunState::Backoff);
  const rt::PartRow row = runner.Rows()[Row(Part::Bus)];
  KB_CHECK(row.presence == kb::Presence::Faulted);
  KB_CHECK(row.cause == kb::Status::Fault);
  KB_CHECK_EQ(row.detail, 4U);
}

KB_TEST("review 2 m6: a part value outside the table reads NotFitted, never another row") {
  Runner runner{};
  FakeTargets targets{};
  runner.Step(Ms(0U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Bus) == rt::RunState::Serving);
  KB_CHECK(runner.State(kb_test::Rt(static_cast<Part>(kPartCount))) == rt::RunState::NotFitted);
  KB_CHECK(runner.State(kb_test::Rt(static_cast<Part>(kPartCount + 1U))) ==
           rt::RunState::NotFitted);
}

KB_TEST("runner: a probe that fails keeps the driver's status and detail") {
  Runner runner{};
  FakeTargets targets{};
  targets.answer[Row(Part::Bus)] = rt::MakeProbeStep(rt::ProbeState::Failed, kb::Status::Fault, 9U);
  runner.Step(Ms(0U), ViewOf(runner), targets);
  const rt::PartRow row = runner.Rows()[Row(Part::Bus)];
  KB_CHECK(row.presence == kb::Presence::Faulted);
  KB_CHECK(row.cause == kb::Status::Fault);
  KB_CHECK_EQ(row.detail, 9U);
  targets.answer[Row(Part::Bus)] = rt::MakeProbeStep(rt::ProbeState::Working);
  runner.Step(Ms(100U), ViewOf(runner), targets); // the back-off ends: a new attempt
  KB_CHECK(runner.Rows()[Row(Part::Bus)].presence == kb::Presence::Probing);
  KB_CHECK_EQ(runner.Rows()[Row(Part::Bus)].detail, 0U);
  targets.answer[Row(Part::Bus)] = rt::MakeProbeStep(rt::ProbeState::Ready);
  runner.Step(Ms(101U), ViewOf(runner), targets); // it starts
  KB_CHECK(runner.Rows()[Row(Part::Bus)].presence == kb::Presence::Ok);
  KB_CHECK_EQ(runner.Rows()[Row(Part::Bus)].detail, 0U);
  for (uint64_t t = 102U; t < 104U; ++t) { // serving steps follow
    runner.Step(Ms(t), ViewOf(runner), targets);
  }
  KB_CHECK(runner.State(Part::Bus) == rt::RunState::Serving);
  KB_CHECK(runner.Rows()[Row(Part::Bus)].cause == kb::Status::Ok);
  KB_CHECK_EQ(runner.Rows()[Row(Part::Bus)].detail, 0U); // the old failure's code is gone
}

KB_TEST("runner: a lost dependency blocks a part; when it is back the part is probed afresh") {
  Runner runner{};
  FakeTargets targets{};
  Settle(runner, targets);
  Presences view = ViewOf(runner);
  view[Row(Part::Bus)] = kb::Presence::Faulted;
  runner.Step(Ms(5U), view, targets);
  KB_CHECK(runner.State(Part::Chip) == rt::RunState::Blocked);
  KB_CHECK(runner.Rows()[Row(Part::Chip)].cause == kb::Status::NotReady);
  view = ViewOf(runner);
  view[Row(Part::Bus)] = kb::Presence::Faulted;
  runner.Step(Ms(6U), view, targets);
  KB_CHECK(runner.State(Part::Sensor) == rt::RunState::Blocked); // behind the chip
  const uint32_t begins = targets.begins[Row(Part::Chip)];
  runner.Step(Ms(7U), ViewOf(runner), targets);
  KB_CHECK_EQ(targets.begins[Row(Part::Chip)], begins + 1U);
  KB_CHECK(runner.State(Part::Chip) == rt::RunState::Serving);
}

KB_TEST("runner: one Probe() call per step, round-robin over the probing parts") {
  Runner runner{};
  FakeTargets targets{};
  targets.answer[Row(Part::Bus)] = rt::MakeProbeStep(rt::ProbeState::Working);
  targets.answer[Row(Part::Chip)] = rt::MakeProbeStep(rt::ProbeState::Working);
  Presences view{};
  view[Row(Part::Region)] = kb::Presence::Ok;
  view[Row(Part::Bus)] = kb::Presence::Ok; // the chip may start while the bus still probes
  for (uint64_t t = 0U; t < 5U; ++t) {
    runner.Step(Ms(t), view, targets);
    KB_CHECK_EQ(targets.probes[Row(Part::Bus)] + targets.probes[Row(Part::Chip)],
                static_cast<uint32_t>(t + 1U));
  }
  KB_CHECK_EQ(targets.probes[Row(Part::Bus)], 3U);
  KB_CHECK_EQ(targets.probes[Row(Part::Chip)], 2U);
}

KB_TEST("presence: from a handler's health, and from a failed probe") {
  kb::handlers::HealthRecord h{};
  h.state = kb::handlers::HealthState::Ready;
  KB_CHECK(rt::PresenceFromHealth(h) == kb::Presence::Ok);
  h.state = kb::handlers::HealthState::Degraded;
  KB_CHECK(rt::PresenceFromHealth(h) == kb::Presence::Degraded);
  h.state = kb::handlers::HealthState::Faulted;
  KB_CHECK(rt::PresenceFromHealth(h) == kb::Presence::Faulted);
  h.state = kb::handlers::HealthState::Recovering;
  KB_CHECK(rt::PresenceFromHealth(h) == kb::Presence::Probing);
  h.state = kb::handlers::HealthState::Unknown;
  KB_CHECK(rt::PresenceFromHealth(h) == kb::Presence::Probing);
  KB_CHECK(rt::PresenceFromFailure(kb::Status::NoDevice) == kb::Presence::Absent);
  KB_CHECK(rt::PresenceFromFailure(kb::Status::CrcMismatch) == kb::Presence::Absent);
  KB_CHECK(rt::PresenceFromFailure(kb::Status::Timeout) == kb::Presence::Absent);
  KB_CHECK(rt::PresenceFromFailure(kb::Status::Fault) == kb::Presence::Faulted);
  KB_CHECK(rt::PresenceFromFailure(kb::Status::Ok) == kb::Presence::Probing);
}

// Review 2 B2: five parts of one owner context, no dependencies, the default budget (100 ms) and
// back-off; the context steps every millisecond (`Table`) or every 4 ms (`Table4ms`).
namespace five {

enum class P : uint8_t { A, B, C, D, E };
enum class C : uint8_t { Safety, Owner };
enum class D : uint8_t { Only };

constexpr std::size_t kCount = 5U;

constexpr rt::PartSpec<P, C> Spec(P p) noexcept {
  rt::PartSpec<P, C> s{};
  s.part = p;
  s.owner = C::Owner;
  return s;
}

constexpr rt::ContextSpec<C, D> Ctx(C c, bool safety, uint32_t period_us) noexcept {
  rt::ContextSpec<C, D> s{};
  s.context = c;
  s.domain = D::Only;
  s.safety = safety;
  s.period_us = period_us;
  return s;
}

template <uint32_t PeriodUs>
struct TableAt {
  using Part = P;
  using Context = C;
  using Domain = D;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::size_t kRequesters = 1U;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::PartSpec<P, C>, kCount> kParts{Spec(P::A), Spec(P::B), Spec(P::C),
                                                                 Spec(P::D), Spec(P::E)};
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::ContextSpec<C, D>, 2> kContexts{Ctx(C::Safety, true, PeriodUs),
                                                                  Ctx(C::Owner, false, PeriodUs)};
};

using Table = TableAt<1000U>;
using Table4ms = TableAt<4000U>;
using TableOdd = TableAt<11111U>; // 9 periods are 99,999 us: one short of the 100 ms budget

static_assert(rt::IsValid<Table>());
static_assert(rt::IsValid<Table4ms>());
static_assert(rt::IsValid<TableOdd>());

// Each part needs `needed` probe steps of one attempt to start; a busy part answers Busy for ever.
struct Targets {
  std::array<uint32_t, kCount> needed{30U, 30U, 30U, 30U, 30U};
  std::array<bool, kCount> busy{};
  std::array<uint32_t, kCount> begins{};
  std::array<uint32_t, kCount> probes{};
  std::array<uint32_t, kCount> attempt{};

  static std::size_t Row(P p) noexcept {
    return static_cast<std::size_t>(p);
  }
  void BeginProbe(P p) noexcept {
    ++begins[Row(p)];
    attempt[Row(p)] = 0U;
  }
  rt::ProbeStep Probe(P p, kb::Instant /*now*/) noexcept {
    const std::size_t i = Row(p);
    ++probes[i];
    ++attempt[i];
    rt::ProbeStep step = rt::MakeProbeStep(rt::ProbeState::Working);
    if (busy[i]) {
      step = rt::MakeProbeStep(rt::ProbeState::Failed, kb::Status::Busy);
    } else if (attempt[i] >= needed[i]) {
      step = rt::MakeProbeStep(rt::ProbeState::Ready);
    } else {
      // Still working.
    }
    return step;
  }
  [[nodiscard]] kb::Presence Live(P /*p*/) const noexcept {
    return kb::Presence::Ok;
  }
  [[nodiscard]] bool Fitted(P /*p*/) const noexcept {
    return true;
  }
};

using Runner5 = rt::StartRunner<Table, C::Owner>;
using Runner5Slow = rt::StartRunner<Table4ms, C::Owner>;
using Runner5Odd = rt::StartRunner<TableOdd, C::Owner>;
using View5 = std::array<kb::Presence, kCount>;

} // namespace five

KB_TEST("review 2 B2: five healthy parts probing at once all start within their own budgets") {
  five::Runner5 runner{};
  five::Targets targets{};
  const five::View5 view{};
  runner.Step(Ms(0U), view, targets);
  KB_CHECK_EQ(targets.probes[0], 1U); // round-robin starts at the first part
  KB_CHECK_EQ(targets.probes[1], 0U);
  uint64_t serving_at = 0U;
  for (uint64_t t = 1U; (t < 1000U) && (serving_at == 0U); ++t) {
    runner.Step(Ms(t), view, targets);
    bool all = true;
    for (std::size_t i = 0U; i < five::kCount; ++i) {
      all = all && (runner.State(static_cast<five::P>(i)) == rt::RunState::Serving);
    }
    serving_at = all ? (t + 1U) : 0U;
  }
  // Each part needs 30 turns; five share the probe turns, so 150 steps start them all. Charging
  // wall time (100 ms) timed every one of them out, together, for ever.
  KB_CHECK_EQ(serving_at, 150U);
  for (std::size_t i = 0U; i < five::kCount; ++i) {
    KB_CHECK_EQ(targets.begins[i], 1U); // one attempt each: none timed out
    KB_CHECK_EQ(targets.probes[i], 30U);
  }
}

KB_TEST("review 2 B2: a busy part's budget ends after its own turns, not after wall time") {
  five::Runner5 runner{};
  five::Targets targets{};
  targets.busy[0] = true;
  targets.busy[1] = true;
  targets.needed = {1U, 1U, 1U, 1U, 1U};
  const five::View5 view{};
  uint64_t timed_out_at = 0U;
  for (uint64_t t = 0U; (t < 1000U) && (timed_out_at == 0U); ++t) {
    runner.Step(Ms(t), view, targets);
    timed_out_at = (runner.State(five::P::A) == rt::RunState::Backoff) ? t : 0U;
  }
  // A shares its turns with B: 100 calls of one 1 ms period each take about 200 steps, twice the
  // wall-time budget, and the turn that finds the budget spent makes no call.
  KB_CHECK_EQ(targets.probes[0], 100U);
  KB_CHECK(timed_out_at > 190U);
  KB_CHECK(runner.Rows()[0].presence == kb::Presence::Absent);
  KB_CHECK(runner.Rows()[0].cause == kb::Status::Timeout);
  KB_CHECK_EQ(runner.Rows()[0].detail, 0U);
  KB_CHECK(runner.State(five::P::C) == rt::RunState::Serving);
}

KB_TEST("review 2 B2: a late step costs a probing part nothing; only its calls are charged") {
  Runner runner{};
  FakeTargets targets{};
  targets.answer[Row(Part::Bus)] = rt::MakeProbeStep(rt::ProbeState::Working);
  runner.Step(Ms(0U), ViewOf(runner), targets);
  runner.Step(Ms(500U), ViewOf(runner), targets); // the context stalled for half a second
  KB_CHECK(runner.State(Part::Bus) == rt::RunState::Probing);
  for (uint64_t t = 501U; t < 508U; ++t) {
    runner.Step(Ms(t), ViewOf(runner), targets);
  }
  KB_CHECK_EQ(targets.probes[Row(Part::Bus)], 9U);
  runner.Step(Ms(508U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Bus) == rt::RunState::Probing); // 10 calls: 10 ms of a 10 ms budget
  KB_CHECK_EQ(targets.probes[Row(Part::Bus)], 10U);
  runner.Step(Ms(509U), ViewOf(runner), targets);
  KB_CHECK(runner.State(Part::Bus) == rt::RunState::Backoff);
  KB_CHECK_EQ(targets.probes[Row(Part::Bus)], 10U);
}

KB_TEST("review 2 N1: a probe call costs the context's own declared period, here 4 ms") {
  five::Runner5Slow runner{};
  five::Targets targets{};
  targets.busy[0] = true;
  targets.needed = {1U, 1U, 1U, 1U, 1U};
  const five::View5 view{};
  for (uint64_t t = 0U; (t < 1000U) && (runner.State(five::P::A) != rt::RunState::Backoff); ++t) {
    runner.Step(Ms(t * 4U), view, targets);
  }
  KB_CHECK(runner.State(five::P::A) == rt::RunState::Backoff);
  KB_CHECK_EQ(targets.probes[0], 25U); // 25 calls of 4 ms each spend the 100 ms budget
}

KB_TEST("runner: a call is made while any budget is left, even when it overruns the budget") {
  five::Runner5Odd runner{};
  five::Targets targets{};
  targets.busy[0] = true;
  targets.needed = {1U, 1U, 1U, 1U, 1U};
  const five::View5 view{};
  for (uint64_t t = 0U; (t < 1000U) && (runner.State(five::P::A) != rt::RunState::Backoff); ++t) {
    runner.Step(Ms(t * 12U), view, targets);
  }
  KB_CHECK_EQ(targets.probes[0], 10U); // after 9 calls 1 us was left: a 10th call
}
