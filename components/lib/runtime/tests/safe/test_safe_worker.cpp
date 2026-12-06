// Safe stop (stop_line.hpp, safe_worker.hpp): stage 1 cuts register-level lines with CutAll; stage
// 2 drives each bus target to safe in its owner context. M4: a read-back without proof never
// confirms. M5: a failing target is worked again every step, the round turns overdue at its
// deadline and nothing is abandoned. B1: a composed owner step runs stage 2 before any queued
// command, so a full command ring never delays a stop. Review 2 B1: a requester that trips every
// step neither starves the targets nor hides `overdue`. Review 2 B3: a trip takes the drive
// authority before the step's real-time work, and no grant lands while stage 2 still works.
// Review 2 n1: a trip that lands during the last StopStep of a round holds the authority again in
// the same step.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstddef>
#include <cstdint>

#include "kb/runtime/authority.hpp"
#include "kb/runtime/request_ring.hpp"
#include "kb/runtime/safe_line.hpp"
#include "kb/runtime/safe_worker.hpp"
#include "kb/runtime/stop_line.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;

namespace {

constexpr std::size_t kTargets = 3U;
constexpr std::size_t kButton = 0U;

rt::SafeStep MakeStep(bool done, bool safe, bool proven, kb::Status status) noexcept {
  rt::SafeStep s{};
  s.done = done;
  s.safe = safe;
  s.proven = proven;
  s.status = status;
  return s;
}

const rt::SafeStep kProven = MakeStep(true, true, true, kb::Status::Ok);

// Fake stage-2 targets: each answers `answer` and counts its StopStep() calls.
struct FakeTargets {
  std::array<rt::SafeStep, kTargets> answer{kProven, kProven, kProven};
  std::array<bool, kTargets> vacuous{};
  std::array<uint32_t, kTargets> steps{};
  uint32_t* log{nullptr};                // the order of calls in a composed step
  uint32_t* log_next{nullptr};           // the next log position
  rt::SafeLine<2U, 1U>* remote{nullptr}; // trips from inside StopStep() call `trip_on_call`
  uint32_t trip_on_call{0U};
  uint32_t calls{0U};

  rt::SafeStep StopStep(std::size_t i, kb::Instant /*now*/) noexcept {
    ++steps[i];
    ++calls;
    if ((remote != nullptr) && (calls == trip_on_call)) {
      static_cast<void>(remote->Trip()); // e.g. another image, while this bus transaction runs
    }
    if (log != nullptr) {
      log[*log_next] = 100U + static_cast<uint32_t>(i);
      ++(*log_next);
    }
    return answer[i];
  }
  [[nodiscard]] bool Vacuous(std::size_t i) const noexcept {
    return vacuous[i];
  }
};

static_assert(rt::SafeTargets<FakeTargets>);

// A default SafeStep claims nothing: not done, not safe, not proven.
static_assert((!rt::SafeStep{}.done) && (!rt::SafeStep{}.safe) && (!rt::SafeStep{}.proven));

using Worker = rt::SafeWorker<2U, kTargets>;

constexpr kb::Instant Ms(uint64_t ms) noexcept {
  return kb::Instant{ms * 1000U};
}

// A register-level stop line (a GPIO or a timer output) that records its cut.
struct GpioLine {
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr bool kRegisterLevel = true;
  bool cut{false};
  void Cut() noexcept {
    cut = true;
  }
  [[nodiscard]] kb::Result<bool> ReadBack() const noexcept {
    return kb::Result<bool>::Success(cut);
  }
};

static_assert(rt::StopLine<GpioLine>);

} // namespace

KB_TEST("stage 1: CutAll cuts every register-level line; the read-back shows the safe level") {
  GpioLine enable{};
  GpioLine pump{};
  rt::CutAll(enable, pump);
  KB_CHECK(enable.cut && pump.cut);
  KB_CHECK(enable.ReadBack().IsOk() && enable.ReadBack().Value());
}

KB_TEST("worker: nothing happens before a trip; a trip opens a round worked one target per step") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  worker.Step(Ms(0U), targets);
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(!worker.Progress().overdue);
  KB_CHECK_EQ(targets.steps[0] + targets.steps[1] + targets.steps[2], 0U);
  const uint32_t round = line.Trip().Ticket();
  for (uint64_t t = 1U; t <= 3U; ++t) {
    worker.Step(Ms(t), targets);
    KB_CHECK_EQ(targets.steps[0] + targets.steps[1] + targets.steps[2],
                static_cast<uint32_t>(t)); // one bus transaction per step
  }
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(worker.State<2U>() == rt::TargetState::Confirmed);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, round) == rt::SafeState::Safe);
}

KB_TEST("M4: a target safe by its read-back but without proof is Unconfirmed, never Safe") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[1] = MakeStep(true, true, false, kb::Status::Ok); // an all-zero frame reads "off"
  const uint32_t round = line.Trip().Ticket();
  for (uint64_t t = 0U; t < 3U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(worker.State<1U>() == rt::TargetState::Unconfirmed);
  KB_CHECK_EQ(worker.Progress().unconfirmed, 1U);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, round) == rt::SafeState::Unconfirmed);
}

KB_TEST("M5: a failing target is worked again every step, turns overdue, and is never abandoned") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[0] = MakeStep(false, false, false, kb::Status::Timeout);
  const uint32_t round = line.Trip().Ticket();
  for (uint64_t t = 0U; t < 49U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(worker.Progress().working);
  KB_CHECK(!worker.Progress().overdue);
  KB_CHECK(worker.State<0U>() == rt::TargetState::Pending);
  KB_CHECK(targets.steps[0] >= 47U); // the others finished; it gets every step after that
  worker.Step(Ms(50U), targets);
  KB_CHECK(worker.Progress().overdue); // past the deadline, still worked
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, round) == rt::SafeState::Working);
  const uint32_t before = targets.steps[0];
  worker.Step(Ms(500U), targets);
  KB_CHECK_EQ(targets.steps[0], before + 1U);
  targets.answer[0] = kProven; // the bus recovers
  worker.Step(Ms(501U), targets);
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(!worker.Progress().overdue);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, round) == rt::SafeState::Safe);
}

KB_TEST("worker: a target absent and never energised is VacuousSafe and is not stepped") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.vacuous = {true, false, true};
  static_cast<void>(line.Trip());
  worker.Step(Ms(0U), targets);
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(worker.State<0U>() == rt::TargetState::VacuousSafe);
  KB_CHECK_EQ(targets.steps[0], 0U);
  KB_CHECK_EQ(targets.steps[1], 1U);
  KB_CHECK_EQ(worker.Progress().unconfirmed, 0U);
}

KB_TEST("worker: a trip during a round is covered by the next round, which follows at once") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  rt::SafeLine<2U, 1U> peer{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  const uint32_t first = line.Trip().Ticket();
  worker.Step(Ms(0U), targets);
  worker.Step(Ms(1U), targets);
  const uint32_t second = peer.Trip().Ticket();
  worker.Step(Ms(2U), targets); // the open round goes on: target 2, then it closes
  KB_CHECK_EQ(targets.steps[2], 1U);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, first) == rt::SafeState::Safe);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), 1U, second) == rt::SafeState::Working);
  KB_CHECK(worker.Progress().working);                      // the next round opened at once
  KB_CHECK(worker.State<1U>() == rt::TargetState::Pending); // confirmed in the old round
  for (uint64_t t = 3U; t <= 5U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(!worker.Progress().working);
  KB_CHECK_EQ(targets.steps[0] + targets.steps[1] + targets.steps[2], 6U);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, first) == rt::SafeState::Safe);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), 1U, second) == rt::SafeState::Safe);
}

KB_TEST("review 2 B1: a requester that trips every step: every target is worked, rounds close") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  uint32_t trip_at_10 = 0U;
  for (uint64_t t = 0U; t < 30U; ++t) {
    const uint32_t round = line.Trip().Ticket(); // e.g. a fault that re-trips while it lasts
    trip_at_10 = (t == 10U) ? round : trip_at_10;
    worker.Step(Ms(t), targets);
    KB_CHECK(!worker.Progress().overdue);
  }
  KB_CHECK(targets.steps[0] >= 9U);
  KB_CHECK(targets.steps[1] >= 9U);
  KB_CHECK(targets.steps[2] >= 9U);
  // The trip of step 10 was covered within two rounds (six steps).
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, trip_at_10) == rt::SafeState::Safe);
  KB_CHECK(drive.Held()); // trips keep coming: grants stay refused
}

KB_TEST("review 2 B1: overdue is timed from the first uncovered trip; a new trip never clears it") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[0] = MakeStep(false, false, false, kb::Status::Timeout);
  for (uint64_t t = 0U; t < 50U; ++t) {
    static_cast<void>(line.Trip());
    worker.Step(Ms(t), targets);
    KB_CHECK(!worker.Progress().overdue);
  }
  for (uint64_t t = 50U; t <= 100U; ++t) {
    static_cast<void>(line.Trip());
    worker.Step(Ms(t), targets);
    KB_CHECK(worker.Progress().overdue);
  }
  KB_CHECK_EQ(targets.steps[1], 1U); // the other targets were worked in the first round
  KB_CHECK_EQ(targets.steps[2], 1U);
  targets.answer[0] = kProven; // the bus recovers: the first round closes
  const uint32_t at_101 = line.Trip().Ticket();
  worker.Step(Ms(101U), targets);
  KB_CHECK(worker.Progress().working); // the next round covers the trips of steps 1 to 101
  KB_CHECK(worker.Progress().overdue); // and the first of them is 100 ms old
  for (uint64_t t = 102U; t <= 104U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, at_101) == rt::SafeState::Safe);
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(!worker.Progress().overdue);
  KB_CHECK(!drive.Held()); // every trip covered: the owner may grant again
}

KB_TEST("review 2 N1: overdue is timed from the trip, not from the start of time") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[0] = MakeStep(false, false, false, kb::Status::Timeout);
  worker.Step(Ms(900U), targets);
  static_cast<void>(line.Trip()); // the first trip comes long after the deadline from t = 0
  for (uint64_t t = 1000U; t < 1050U; ++t) {
    worker.Step(Ms(t), targets);
    KB_CHECK(!worker.Progress().overdue);
  }
  worker.Step(Ms(1050U), targets);
  KB_CHECK(worker.Progress().overdue);
}

KB_TEST("review 2 n1: a trip during the last StopStep of a round holds again in the same step") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  rt::SafeLine<2U, 1U> remote{cell}; // another image: it cannot reach `drive`
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.remote = &remote;
  targets.trip_on_call = 3U; // the round's last bus transaction
  static_cast<void>(line.Trip());
  worker.Step(Ms(0U), targets);
  worker.Step(Ms(1U), targets);
  worker.Step(Ms(2U), targets); // the round closes and releases, then sees the remote trip
  KB_CHECK(drive.Held());
  KB_CHECK(worker.Progress().working);                 // the next round opened at once
  const kb::Outcome late = drive.Grant(drive.Epoch()); // a grant later in the same step
  KB_CHECK(late.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(!drive.Granted());
  for (uint64_t t = 3U; t <= 5U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(!drive.Held());
  KB_CHECK(drive.Grant(drive.Epoch()).IsDoneOk());
}

KB_TEST("review 2 B3: a trip without a local revoke takes the drive before the real-time work") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell}; // e.g. another image: it cannot reach `drive`
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  KB_REQUIRE(drive.Grant(drive.Epoch()).IsDoneOk());
  const uint32_t command_epoch = drive.Epoch();
  worker.Step(Ms(0U), targets);
  KB_CHECK(drive.Valid(command_epoch)); // no trip: the drive command may act
  static_cast<void>(line.Trip());
  worker.Step(Ms(1U), targets);          // step 1 of the owner step
  KB_CHECK(!drive.Valid(command_epoch)); // step 2, the real-time work, must zero the drive
  KB_CHECK(drive.Held());
}

KB_TEST("review 2 B3: a grant while stage 2 still works is refused NotPermitted, then allowed") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[1] = MakeStep(false, false, false, kb::Status::Nack);
  drive.Revoke(); // stage 1
  static_cast<void>(line.Trip());
  for (uint64_t t = 0U; t < 10U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(worker.Progress().working);
  const kb::Outcome early = drive.Grant(drive.Epoch()); // an operator reset during stage 2
  KB_CHECK(early.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(early.Code() == kb::Status::NotPermitted);
  KB_CHECK(!drive.Granted());
  targets.answer[1] = kProven;
  worker.Step(Ms(10U), targets);
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(drive.Grant(drive.Epoch()).IsDoneOk());
}

KB_TEST("worker: a context with no stage-2 target confirms a round at once") {
  rt::SafeLineCell<2U> cell{};
  rt::SafeLine<2U, kButton> line{cell};
  rt::Authority drive{};
  rt::SafeWorker<2U, 0U> worker{cell, drive, 50U};
  FakeTargets targets{};
  const uint32_t round = line.Trip().Ticket();
  worker.Step(Ms(0U), targets);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, round) == rt::SafeState::Safe);
  KB_CHECK(!drive.Held());
  KB_CHECK_EQ(targets.steps[0], 0U); // nothing to work: no StopStep() call
}

namespace {

struct Cmd {
  uint32_t op{0U};
};

// A composed owner step in the order ADR-0037 sets: stage 2 first, then the command ring.
struct OwnerStep {
  Worker worker;
  rt::RingConsumer<Cmd, Cmd, 4U> commands;
  FakeTargets targets{};
  std::array<uint32_t, 16> log{};
  uint32_t next{0U};

  void Step(kb::Instant now) noexcept {
    targets.log = log.data();
    targets.log_next = &next;
    worker.Step(now, targets);
    static_cast<void>(commands.Drain(
        [this](const Cmd& c) noexcept {
          log[next] = c.op;
          ++next;
          return kb::Result<Cmd>::Success(c);
        },
        1U));
  }
};

} // namespace

KB_TEST("B1: with the command ring full, the stop's stage 2 runs before any queued command") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::RingCell<Cmd, Cmd, 4U> ring{};
  OwnerStep owner{Worker{cell, drive, 50U}, rt::RingConsumer<Cmd, Cmd, 4U>{ring}};
  owner.commands.Attach();
  rt::RingProducer<Cmd, Cmd, 4U> app{ring};
  app.Attach();
  for (uint32_t i = 1U; i <= 4U; ++i) {
    static_cast<void>(app.Post(Cmd{i}));
  }
  KB_CHECK(app.Post(Cmd{5U}).Code() == kb::Status::Full);
  rt::SafeLine<2U, kButton> line{cell};
  KB_CHECK(line.Trip().Kind() == kb::OutcomeKind::Pending); // never refused
  owner.Step(Ms(0U));
  KB_CHECK_EQ(owner.log[0], 100U); // a stop target first
  KB_CHECK_EQ(owner.log[1], 1U);   // then one command
  owner.Step(Ms(1U));
  KB_CHECK_EQ(owner.log[2], 101U);
  KB_CHECK_EQ(owner.log[3], 2U);
}

// ADR-0041 point 2 (G4, G5, Q46): first_target, the worker mark, and the operator release.
namespace {

using ServiceWorker = rt::SafeWorker<2U, kTargets, rt::ReleasePolicy::OperatorInService>;

constexpr uint8_t kNoneByte = rt::kNone;

const rt::SafeStep kFailing = MakeStep(false, false, false, kb::Status::Timeout);
const rt::SafeStep kUnproven = MakeStep(true, true, false, kb::Status::Ok);

} // namespace

KB_TEST(
    "G5: a SafeWorker publishes the worker mark from construction; a default progress has none") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  Worker worker{cell, drive, 50U};
  KB_CHECK_EQ(worker.Progress().worker, 1U);
  KB_CHECK_EQ(worker.Progress().first_target, kNoneByte);
  KB_CHECK_EQ(worker.Progress().operator_releases, 0U);
  const rt::SafeProgress<2U> plain{};
  KB_CHECK_EQ(plain.worker, 0U);
  KB_CHECK_EQ(plain.first_target, kNoneByte);
  KB_CHECK_EQ(sizeof(rt::SafeProgress<2U>), 16U); // 4R + 8
}

KB_TEST("G4: first_target is the first Pending target in an open round, then the first "
        "Unconfirmed one when it closes, then kNone") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[0] = kFailing;
  targets.answer[2] = kFailing;
  worker.Step(Ms(0U), targets);
  KB_CHECK_EQ(worker.Progress().first_target, kNoneByte); // no round yet
  static_cast<void>(line.Trip());
  worker.Step(Ms(1U), targets); // target 0 fails (still Pending)
  KB_CHECK(worker.Progress().working);
  KB_CHECK_EQ(worker.Progress().first_target, 0U);
  worker.Step(Ms(2U), targets);                    // target 1 confirms
  worker.Step(Ms(3U), targets);                    // target 2 fails
  KB_CHECK_EQ(worker.Progress().first_target, 0U); // the lowest of the Pending (0 and 2)
  targets.answer[0] = kProven;
  worker.Step(Ms(4U), targets); // target 0 confirms; target 2 is the one left
  KB_CHECK_EQ(worker.Progress().first_target, 2U);
  targets.answer[2] = kUnproven;
  worker.Step(Ms(5U), targets); // target 2: safe without proof, the round closes
  KB_CHECK(!worker.Progress().working);
  KB_CHECK_EQ(worker.Progress().first_target, 2U); // closed: the first Unconfirmed
  // A later round with two unconfirmed targets names the lowest.
  targets.answer[0] = kUnproven;
  static_cast<void>(line.Trip());
  for (uint64_t t = 6U; t <= 9U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(!worker.Progress().working);
  KB_CHECK_EQ(worker.Progress().unconfirmed, 2U);
  KB_CHECK_EQ(worker.Progress().first_target, 0U);
  // A clean round clears it.
  targets.answer = {kProven, kProven, kProven};
  static_cast<void>(line.Trip());
  for (uint64_t t = 10U; t <= 13U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK_EQ(worker.Progress().unconfirmed, 0U);
  KB_CHECK_EQ(worker.Progress().first_target, kNoneByte);
}

KB_TEST("G4: a round that opens as the last one closes shows its first Pending target at once") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  rt::SafeLine<2U, 1U> peer{cell};
  Worker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[1] = kUnproven;
  static_cast<void>(line.Trip());
  worker.Step(Ms(0U), targets);
  worker.Step(Ms(1U), targets);
  static_cast<void>(peer.Trip());
  worker.Step(Ms(2U), targets); // the first round closes, the second opens (all Pending)
  KB_CHECK(worker.Progress().working);
  KB_CHECK_EQ(worker.Progress().first_target, 0U);
}

KB_TEST("Q46: OperatorRelease is refused with no round, and before the round is overdue") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  ServiceWorker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[1] = kFailing;
  kb::Outcome o = worker.OperatorRelease(Ms(1000U)); // no round open
  KB_CHECK(o.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(o.Code() == kb::Status::NotPermitted);
  KB_CHECK_EQ(worker.Progress().operator_releases, 0U);
  static_cast<void>(line.Trip());
  for (uint64_t t = 0U; t < 10U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(worker.Progress().working);
  o = worker.OperatorRelease(Ms(49U)); // open, not overdue
  KB_CHECK(o.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(o.Code() == kb::Status::NotPermitted);
  KB_CHECK(worker.Progress().working);
  KB_CHECK(drive.Held());
  KB_CHECK_EQ(worker.Progress().operator_releases, 0U);
  KB_CHECK(worker.State<1U>() == rt::TargetState::Pending);
}

KB_TEST("Q46: after the deadline OperatorRelease closes the round Unconfirmed, never Safe, "
        "releases the hold and counts itself") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  ServiceWorker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[0] = kFailing; // two targets never confirm
  targets.answer[1] = kFailing;
  drive.Revoke();
  const uint32_t round = line.Trip().Ticket();
  for (uint64_t t = 0U; t <= 50U; ++t) {
    worker.Step(Ms(t), targets);
  }
  KB_CHECK(worker.Progress().overdue);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, round) == rt::SafeState::Working);
  KB_CHECK(drive.Grant(drive.Epoch()).Code() == kb::Status::NotPermitted); // still held
  const kb::Outcome o = worker.OperatorRelease(Ms(51U));
  KB_CHECK(o.IsDoneOk());
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(!worker.Progress().overdue);
  KB_CHECK(worker.State<0U>() == rt::TargetState::Unconfirmed); // never Confirmed
  KB_CHECK(worker.State<1U>() == rt::TargetState::Unconfirmed);
  KB_CHECK(worker.State<2U>() == rt::TargetState::Confirmed); // a proven target stays
  KB_CHECK_EQ(worker.Progress().unconfirmed, 2U);
  KB_CHECK_EQ(worker.Progress().first_target, 0U);
  KB_CHECK_EQ(worker.Progress().operator_releases, 1U);
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, round) == rt::SafeState::Unconfirmed);
  KB_CHECK(!drive.Held());
  KB_CHECK(drive.Grant(drive.Epoch()).IsDoneOk()); // the owner may grant again
  // Nothing is open any more: a second release is refused and the count stays.
  KB_CHECK(worker.OperatorRelease(Ms(60U)).Code() == kb::Status::NotPermitted);
  KB_CHECK_EQ(worker.Progress().operator_releases, 1U);
  // The release left nothing to work: a step with no new trip opens no round and holds nothing.
  const uint32_t calls = targets.calls;
  worker.Step(Ms(65U), targets);
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(!drive.Held());
  KB_CHECK_EQ(targets.calls, calls);
  // A new trip is worked as usual and the counter stays.
  static_cast<void>(line.Trip());
  worker.Step(Ms(70U), targets);
  KB_CHECK(worker.Progress().working);
  KB_CHECK(drive.Held());
  KB_CHECK_EQ(worker.Progress().operator_releases, 1U);
}

KB_TEST("Q46: a trip seen during the round is answered Unconfirmed by the release, not lost") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  ServiceWorker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[1] = kFailing;
  static_cast<void>(line.Trip());
  for (uint64_t t = 0U; t <= 55U; ++t) {
    worker.Step(Ms(t), targets);
  }
  const uint32_t later = line.Trip().Ticket();
  worker.Step(Ms(56U), targets); // seen, covered by the next round (not open yet)
  KB_CHECK(worker.OperatorRelease(Ms(57U)).IsDoneOk());
  KB_CHECK(rt::SafeStateOf(worker.Progress(), kButton, later) == rt::SafeState::Unconfirmed);
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(!drive.Held());
  worker.Step(Ms(58U), targets); // the trip is answered: no round opens for it
  KB_CHECK(!worker.Progress().working);
  KB_CHECK(!drive.Held());
}

KB_TEST("Q46: a trip between the last Step and OperatorRelease holds again at once, so no grant "
        "succeeds, and the next round works it") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  rt::SafeLine<2U, 1U> other{cell}; // requester B, e.g. another image
  ServiceWorker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[1] = kFailing;
  static_cast<void>(line.Trip());
  for (uint64_t t = 0U; t <= 55U; ++t) {
    worker.Step(Ms(t), targets);
  }
  drive.Revoke();                                 // B's stage 1 ...
  const uint32_t b_round = other.Trip().Ticket(); // ... and its trip, after the last Step()
  KB_CHECK(worker.OperatorRelease(Ms(56U)).IsDoneOk());
  KB_CHECK(drive.Held()); // the line was read after the release: the hold is back
  KB_CHECK(drive.Grant(drive.Epoch()).Code() == kb::Status::NotPermitted);
  KB_CHECK(!drive.Granted());
  KB_CHECK(rt::SafeStateOf(worker.Progress(), 1U, b_round) == rt::SafeState::Working);
  targets.answer[1] = kProven;
  for (uint64_t t = 57U; t <= 60U; ++t) {
    worker.Step(Ms(t), targets); // B's trip is a round of its own, worked normally
  }
  KB_CHECK(rt::SafeStateOf(worker.Progress(), 1U, b_round) == rt::SafeState::Safe);
  KB_CHECK(!drive.Held());
  KB_CHECK(drive.Grant(drive.Epoch()).IsDoneOk());
}

KB_TEST("Q46: a reopened round is released in the same step when its first trip is past the "
        "deadline") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  rt::SafeLine<2U, 1U> other{cell};
  ServiceWorker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[0] = kFailing;
  static_cast<void>(line.Trip());
  worker.Step(Ms(0U), targets);
  worker.Step(Ms(1U), targets);
  const uint32_t second = other.Trip().Ticket();
  worker.Step(Ms(2U), targets); // B's trip is seen at 2 ms: round 1 does not cover it
  targets.answer[0] = kProven;
  worker.Step(Ms(100U), targets); // round 1 closes; round 2 reopens, timed from 2 ms: overdue
  KB_CHECK(worker.Progress().working);
  KB_CHECK(worker.Progress().overdue);
  const kb::Outcome o = worker.OperatorRelease(Ms(100U)); // the same step
  KB_CHECK(o.IsDoneOk());
  KB_CHECK(rt::SafeStateOf(worker.Progress(), 1U, second) == rt::SafeState::Unconfirmed);
  KB_CHECK(!worker.Progress().working);
  KB_CHECK_EQ(worker.Progress().operator_releases, 1U);
  KB_CHECK(!drive.Held());
}

KB_TEST("Q46: operator_releases saturates at 65535 and never wraps to 0") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  rt::SafeLine<2U, kButton> line{cell};
  ServiceWorker worker{cell, drive, 50U};
  FakeTargets targets{};
  targets.answer[1] = kFailing;
  for (uint32_t n = 0U; n < 65540U; ++n) {
    const uint64_t base = static_cast<uint64_t>(n) * 100U;
    static_cast<void>(line.Trip());
    worker.Step(Ms(base), targets);
    KB_CHECK(worker.OperatorRelease(Ms(base + 60U)).IsDoneOk());
  }
  KB_CHECK_EQ(worker.Progress().operator_releases, 65535U);
}

KB_TEST("G4: a context may have 254 targets, the most a byte index allows") {
  rt::SafeLineCell<2U> cell{};
  rt::Authority drive{};
  const rt::SafeWorker<2U, 254U> worker{cell, drive, 50U};
  KB_CHECK_EQ(worker.Progress().worker, 1U);
  KB_CHECK_EQ(worker.Progress().first_target, kNoneByte);
}
