// The presence hub (presence_hub.hpp): a domain's view of every part from the status cells of its
// owner contexts and its peers. A context or peer never heard reads Probing/NotReady, a late one
// keeps its last copy, a silent one reads Probing/Timeout (never its last good presence); a
// Blocked part names its root; Missing() lists the parts a mode cannot have; a stop round is
// combined over the owner contexts (M3) and published per requester for the other domains (review
// 2 M3). M10: a second table with other enums, other contexts and other counts runs the same code.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

#include "kb_test.hpp"
#include "start/start_test_table.hpp"

using namespace start_test;

namespace {

using Status = rt::ContextStatus<Table>;
using Domain = rt::DomainStatus<Table>;
using Set = kb::PartSet<Part, kPartCount>;

constexpr rt::FreshnessPolicy kPolicy{50000U, 200000U}; // late after 50 ms, silent after 200 ms

// The cells of the test, as an image of D0 sees them.
struct Board {
  rt::SnapshotCell<Status> owner{};
  rt::SnapshotCell<Domain> peer{};
  Hub hub{Hub::ContextCells{nullptr, &owner, nullptr, nullptr}, Hub::DomainCells{nullptr, &peer},
          kPolicy};
  Runner runner{};
  FakeTargets targets{};

  // One owner step at `t` (the hub's view in, the status cell out) and one safety step.
  void Step(kb::Instant t) noexcept {
    runner.Step(t, hub.Presences(), targets);
    Status s{};
    s.rows = runner.Rows();
    owner.Publish(s);
    hub.Refresh(t);
  }
};

rt::PartRow OkRow(Part p) noexcept {
  rt::PartRow r{};
  r.presence = kb::Presence::Ok;
  r.root = static_cast<uint16_t>(Row(p));
  return r;
}

} // namespace

KB_TEST("hub: before any cell moved, the fatal region is Ok and the rest Probing/NotReady") {
  Board b{};
  b.hub.Refresh(Ms(0U));
  KB_CHECK(b.hub.Entry(Part::Region).presence == kb::Presence::Ok);
  KB_CHECK(b.hub.Entry(Part::Bus).presence == kb::Presence::Probing);
  KB_CHECK(b.hub.Entry(Part::Bus).cause == kb::Status::NotReady);
  KB_CHECK(b.hub.Entry(Part::Remote).presence == kb::Presence::Probing);
  KB_CHECK(b.hub.Entry(Part::Remote).cause == kb::Status::NotReady);
  KB_CHECK_EQ(b.hub.Entry(Part::Region).detail, 0U);
  KB_CHECK_EQ(b.hub.Entry(Part::Bus).detail, 0U);
  KB_CHECK_EQ(b.hub.Entry(Part::Remote).detail, 0U);
}

KB_TEST("hub: the owner's rows come through; a late cell keeps them; a silent one reads Timeout") {
  Board b{};
  for (uint64_t t = 0U; t < 4U; ++t) {
    b.Step(Ms(t));
  }
  KB_CHECK(b.hub.Entry(Part::Bus).presence == kb::Presence::Ok);
  KB_CHECK(b.hub.Entry(Part::Sensor).presence == kb::Presence::Ok);
  KB_CHECK(b.hub.Entry(Part::Spare).presence == kb::Presence::NotFitted);
  KB_CHECK(b.hub.Presences()[Row(Part::Chip)] == kb::Presence::Ok);
  b.hub.Refresh(Ms(3U + 60U)); // late: still its last copy
  KB_CHECK(b.hub.Entry(Part::Chip).presence == kb::Presence::Ok);
  b.hub.Refresh(Ms(3U + 200U)); // silent: never its last good presence
  KB_CHECK(b.hub.Entry(Part::Chip).presence == kb::Presence::Probing);
  KB_CHECK(b.hub.Entry(Part::Chip).cause == kb::Status::Timeout);
  KB_CHECK(b.hub.Entry(Part::Region).presence == kb::Presence::Ok); // fatal: checked at start
}

KB_TEST("hub: a Blocked part names the first cause of its chain; Missing lists unusable parts") {
  Board b{};
  for (uint64_t t = 0U; t < 4U; ++t) {
    b.Step(Ms(t));
  }
  b.targets.live[Row(Part::Bus)] = kb::Presence::Faulted;
  for (uint64_t t = 4U; t < 8U; ++t) {
    b.Step(Ms(t));
  }
  KB_CHECK(b.hub.Entry(Part::Bus).presence == kb::Presence::Faulted);
  KB_CHECK(b.hub.Entry(Part::Chip).presence == kb::Presence::Blocked);
  KB_CHECK(b.hub.Entry(Part::Chip).root == Part::Bus);
  KB_CHECK(b.hub.Entry(Part::Sensor).presence == kb::Presence::Blocked);
  KB_CHECK(b.hub.Entry(Part::Sensor).root == Part::Bus); // through the chip
  KB_CHECK_EQ(b.hub.Status().parts[Row(Part::Sensor)].root, Row(Part::Bus));
  Set required{};
  static_cast<void>(required.Insert(Part::Region).Insert(Part::Chip).Insert(Part::Sensor));
  const Set missing = b.hub.Missing(required);
  KB_CHECK_EQ(missing.Count(), 2U);
  KB_CHECK(missing.Contains(Part::Chip) && missing.Contains(Part::Sensor));
}

KB_TEST("hub: a peer's parts come from its domain status; a silent peer reads Timeout") {
  Board b{};
  Domain d{};
  d.parts[Row(Part::Remote)] = OkRow(Part::Remote);
  d.parts[Row(Part::Bus)] = OkRow(Part::Bus); // the peer's view of our parts is not used
  b.peer.Publish(d);
  b.hub.Refresh(Ms(0U));
  KB_CHECK(b.hub.Entry(Part::Remote).presence == kb::Presence::Ok);
  KB_CHECK(b.hub.Entry(Part::Bus).presence == kb::Presence::Probing);
  b.hub.Refresh(Ms(200U));
  KB_CHECK(b.hub.Entry(Part::Remote).presence == kb::Presence::Probing);
  KB_CHECK(b.hub.Entry(Part::Remote).cause == kb::Status::Timeout);
}

KB_TEST("hub: the domain status copies every row, the first included; a zeroed row is a default "
        "row (cells are zeroed, never constructed)") {
  Board b{};
  b.hub.Refresh(Ms(0U));
  KB_CHECK(b.hub.Status().parts[Row(Part::Region)].presence == kb::Presence::Ok); // row 0
  using Eight = std::array<uint8_t, 8U>;
  KB_CHECK(std::bit_cast<Eight>(rt::PartRow{}) == Eight{});
  // A zeroed SafeRound is a valid row: round 0, Working, nothing late, context 0 (ADR-0041).
  const rt::SafeRound zero = std::bit_cast<rt::SafeRound>(Eight{});
  KB_CHECK_EQ(zero.covered, 0U);
  KB_CHECK(zero.state == rt::SafeState::Working);
  KB_CHECK_EQ(zero.overdue, 0U);
  KB_CHECK_EQ(sizeof(rt::SafeRound), 8U);
}

KB_TEST("hub: a peer row names its part by index and its root by row; a root outside the table is "
        "the part itself") {
  Board b{};
  Domain d{};
  d.parts[Row(Part::Remote)].presence = kb::Presence::Blocked;
  d.parts[Row(Part::Remote)].cause = kb::Status::NotReady;
  d.parts[Row(Part::Remote)].detail = 0xA5A5U;
  d.parts[Row(Part::Remote)].root = static_cast<uint16_t>(Row(Part::Bus));
  b.peer.Publish(d);
  b.hub.Refresh(Ms(0U));
  const kb::PresenceEntry<Part> e = b.hub.Entry(Part::Remote);
  KB_CHECK(e.part == Part::Remote);
  KB_CHECK(e.presence == kb::Presence::Blocked);
  KB_CHECK(e.cause == kb::Status::NotReady);
  KB_CHECK_EQ(e.detail, 0xA5A5U);
  KB_CHECK(e.root == Part::Bus);
  d.parts[Row(Part::Remote)].root = static_cast<uint16_t>(kPartCount); // just past the table
  b.peer.Publish(d);
  b.hub.Refresh(Ms(1U));
  KB_CHECK(b.hub.Entry(Part::Remote).root == Part::Remote);
}

KB_TEST("M3: the hub reads a stop round from the owner's progress; a silent owner is Working") {
  Board b{};
  b.hub.Refresh(Ms(0U));
  KB_CHECK(b.hub.SafeStatus(0U, 1U) == rt::SafeState::Working); // never heard
  Status s{};
  s.safe.covered = {1U, 0U};
  b.owner.Publish(s);
  b.hub.Refresh(Ms(1U));
  KB_CHECK(b.hub.SafeStatus(0U, 1U) == rt::SafeState::Safe);
  KB_CHECK(b.hub.SafeStatus(0U, 2U) == rt::SafeState::Working);
  KB_CHECK(b.hub.SafeStatus(1U, 1U) == rt::SafeState::Working);
  b.hub.Refresh(Ms(300U));
  KB_CHECK(b.hub.SafeStatus(0U, 1U) == rt::SafeState::Working); // silent: not known safe
}

KB_TEST("review 2 M3: the domain status carries each requester's covered round and its state") {
  Board b{};
  Status s{};
  s.safe.covered = {3U, 1U};
  b.owner.Publish(s);
  b.hub.Refresh(Ms(0U));
  Domain d = b.hub.Status();
  KB_CHECK_EQ(d.safe[0].covered, 3U);
  KB_CHECK_EQ(d.safe[1].covered, 1U);
  KB_CHECK(d.safe[0].state == rt::SafeState::Safe);
  KB_CHECK(d.safe[1].state == rt::SafeState::Safe);
  s.safe.unconfirmed = 1U;
  b.owner.Publish(s);
  b.hub.Refresh(Ms(1U));
  d = b.hub.Status();
  KB_CHECK(d.safe[0].state == rt::SafeState::Unconfirmed);
  b.hub.Refresh(Ms(300U)); // the owner context went silent: nothing is confirmed
  d = b.hub.Status();
  KB_CHECK(d.safe[0].state == rt::SafeState::Working);
  KB_CHECK_EQ(d.safe[0].covered, 0U);
}

KB_TEST("review 2 M3: a requester in another domain sees its stop confirmed in the peer's status") {
  Board b{};
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D1, 0U, 2U) == rt::SafeState::Working); // never heard
  Domain d{};
  d.safe[0] = rt::SafeRound{2U, rt::SafeState::Safe, {}};
  d.safe[1] = rt::SafeRound{0U, rt::SafeState::Safe, {}};
  b.peer.Publish(d);
  b.hub.Refresh(Ms(0U));
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D1, 0U, 1U) == rt::SafeState::Safe);
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D1, 0U, 2U) == rt::SafeState::Safe);
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D1, 0U, 3U) == rt::SafeState::Working); // not covered yet
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D1, 1U, 1U) == rt::SafeState::Working);
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D1, 2U, 0U) == rt::SafeState::Working); // no such requester
  KB_CHECK(b.hub.PeerSafeStatus(kb_test::Rt(static_cast<Dom>(2U)), 0U, 1U) ==
           rt::SafeState::Working); // no such domain
  d.safe[0].state = rt::SafeState::Unconfirmed;
  b.peer.Publish(d);
  b.hub.Refresh(Ms(1U));
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D1, 0U, 2U) == rt::SafeState::Unconfirmed);
  b.hub.Refresh(Ms(250U)); // the peer went silent
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D1, 0U, 2U) == rt::SafeState::Working);
  // Its own domain: the same answer as SafeStatus().
  Status s{};
  s.safe.covered = {1U, 0U};
  b.owner.Publish(s);
  b.hub.Refresh(Ms(251U));
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D0, 0U, 1U) == rt::SafeState::Safe);
  KB_CHECK(b.hub.PeerSafeStatus(Dom::D0, 0U, 2U) == rt::SafeState::Working);
}

KB_TEST("review 2 m6: a part value outside the table reads NotFitted, never another row") {
  Board b{};
  b.hub.Refresh(Ms(0U));
  const kb::PresenceEntry<Part> e = b.hub.Entry(kb_test::Rt(static_cast<Part>(kPartCount)));
  KB_CHECK(e.presence == kb::Presence::NotFitted);
  KB_CHECK(e.cause == kb::Status::InvalidArgument);
  KB_CHECK_EQ(e.detail, 0U);
  KB_CHECK(b.hub.Entry(Part::Region).presence == kb::Presence::Ok);
}

// M10: another product's table: other enums, one domain, a guard and two owner contexts, three
// requesters, a fatal part owned by an owner context. Nothing in kb::runtime names any of it.
namespace other {

enum class Unit : uint8_t { Clock, Flash, Pump, Valve };
enum class Task : uint8_t { Guard, PumpTask, ValveTask };
enum class Only : uint8_t { Board };

constexpr rt::PartSpec<Unit, Task> U(Unit u, Task owner, bool fatal) noexcept {
  rt::PartSpec<Unit, Task> s{};
  s.part = u;
  s.owner = owner;
  s.fatal = fatal;
  return s;
}

constexpr rt::ContextSpec<Task, Only> T(Task t, bool safety) noexcept {
  rt::ContextSpec<Task, Only> s{};
  s.context = t;
  s.domain = Only::Board;
  s.safety = safety;
  s.period_us = 2000U;
  return s;
}

struct Table2 {
  using Part = Unit;
  using Context = Task;
  using Domain = Only;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::size_t kRequesters = 3U;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::PartSpec<Unit, Task>, 4> kParts{
      U(Unit::Clock, Task::Guard, true), U(Unit::Flash, Task::PumpTask, true),
      U(Unit::Pump, Task::PumpTask, false), U(Unit::Valve, Task::ValveTask, false)};
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::ContextSpec<Task, Only>, 3> kContexts{
      T(Task::Guard, true), T(Task::PumpTask, false), T(Task::ValveTask, false)};
};

static_assert(rt::IsValid<Table2>());

struct Targets2 {
  uint32_t flash_probes{0U};
  void BeginProbe(Unit /*u*/) noexcept {}
  rt::ProbeStep Probe(Unit u, kb::Instant /*now*/) noexcept {
    flash_probes += (u == Unit::Flash) ? 1U : 0U;
    return rt::MakeProbeStep(rt::ProbeState::Ready);
  }
  [[nodiscard]] kb::Presence Live(Unit /*u*/) const noexcept {
    return kb::Presence::Ok;
  }
  [[nodiscard]] bool Fitted(Unit /*u*/) const noexcept {
    return true;
  }
};

} // namespace other

KB_TEST("M10: a second table runs the same runner and hub; a stop combines two owner contexts") {
  using other::Table2;
  using other::Unit;
  using Hub2 = rt::PresenceHub<Table2, other::Only::Board>;
  rt::SnapshotCell<rt::ContextStatus<Table2>> pump{};
  rt::SnapshotCell<rt::ContextStatus<Table2>> valve{};
  Hub2 hub{Hub2::ContextCells{nullptr, &pump, &valve}, Hub2::DomainCells{nullptr}, kPolicy};
  rt::StartRunner<Table2, other::Task::PumpTask> runner{};
  other::Targets2 targets{};
  hub.Refresh(Ms(0U));
  runner.Step(Ms(0U), hub.Presences(), targets);
  KB_CHECK(runner.State(Unit::Flash) == rt::RunState::Serving); // fatal: shown Ok, never probed
  KB_CHECK(runner.Rows()[1].presence == kb::Presence::Ok);
  KB_CHECK_EQ(targets.flash_probes, 0U);
  KB_CHECK(runner.State(Unit::Pump) == rt::RunState::Serving);
  rt::ContextStatus<Table2> p{};
  p.rows = runner.Rows();
  p.safe.covered = {0U, 0U, 4U};
  pump.Publish(p);
  rt::ContextStatus<Table2> v{};
  v.safe.working = true; // the valve context has not finished the round
  valve.Publish(v);
  hub.Refresh(Ms(1U));
  KB_CHECK(hub.Entry(Unit::Pump).presence == kb::Presence::Ok);
  KB_CHECK(hub.Entry(Unit::Valve).presence == kb::Presence::NotFitted); // the valve has no rows yet
  KB_CHECK(hub.SafeStatus(2U, 4U) == rt::SafeState::Working);
  v.safe.working = false;
  v.safe.covered = {0U, 0U, 4U};
  v.safe.unconfirmed = 1U;
  valve.Publish(v);
  hub.Refresh(Ms(2U));
  KB_CHECK(hub.SafeStatus(2U, 4U) == rt::SafeState::Unconfirmed);
  v.safe.unconfirmed = 0U;
  valve.Publish(v);
  hub.Refresh(Ms(3U));
  KB_CHECK(hub.SafeStatus(2U, 4U) == rt::SafeState::Safe);
  // The round both contexts covered is the earlier of their counts, wrap-safe.
  p.safe.covered = {0U, 0xFFFFFFFFU, 6U};
  pump.Publish(p);
  v.safe.covered = {0U, 1U, 5U};
  valve.Publish(v);
  hub.Refresh(Ms(4U));
  const rt::DomainStatus<Table2> d = hub.Status();
  KB_CHECK_EQ(d.safe[1].covered, 0xFFFFFFFFU);
  KB_CHECK_EQ(d.safe[2].covered, 5U);
  KB_CHECK(d.safe[2].state == rt::SafeState::Safe);
}

KB_TEST("hub of D1: D0's parts come from D0's domain status; a Blocked part with no dependency is "
        "its own root") {
  using Hub1 = rt::PresenceHub<Table, Dom::D1>;
  rt::SnapshotCell<Domain> d0{};
  rt::SnapshotCell<Status> owner1{};
  Hub1 hub{Hub1::ContextCells{nullptr, nullptr, nullptr, &owner1}, Hub1::DomainCells{&d0, nullptr},
           kPolicy};
  Status s{};
  s.rows[Row(Part::Remote)].presence = kb::Presence::Blocked;
  owner1.Publish(s);
  hub.Refresh(Ms(0U));
  KB_CHECK(hub.Entry(Part::Region).presence == kb::Presence::Probing); // D0 not heard yet
  KB_CHECK(hub.Entry(Part::Remote).presence == kb::Presence::Blocked);
  KB_CHECK(hub.Entry(Part::Remote).root == Part::Remote); // no dependency: nothing else to blame
  kb::PartSet<Part, kPartCount> required{};
  static_cast<void>(required.Insert(Part::Region));
  KB_CHECK(hub.Missing(required).Contains(Part::Region));
  Domain d{};
  d.parts[Row(Part::Region)] = OkRow(Part::Region);
  d0.Publish(d);
  hub.Refresh(Ms(1U));
  KB_CHECK(hub.Entry(Part::Region).presence == kb::Presence::Ok);
  KB_CHECK_EQ(hub.Missing(required).Count(), 0U);
}

// A table whose owner context is row 0 and whose last part needs two others.
namespace first {

enum class Q : uint8_t { A, B, C };
enum class K : uint8_t { Owner, Safety };
enum class O : uint8_t { Only };

constexpr rt::PartSpec<Q, K> S(Q q, uint8_t deps,
                               rt::PartKind kind = rt::PartKind::Plant) noexcept {
  rt::PartSpec<Q, K> s{};
  s.kind = kind;
  s.part = q;
  s.owner = K::Owner;
  s.deps = {Q::A, Q::B, Q::A, Q::A};
  s.dep_count = deps;
  return s;
}

constexpr rt::ContextSpec<K, O> X(K k, bool safety) noexcept {
  rt::ContextSpec<K, O> s{};
  s.context = k;
  s.safety = safety;
  s.period_us = 1000U;
  return s;
}

struct Table3 {
  using Part = Q;
  using Context = K;
  using Domain = O;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::size_t kRequesters = 1U;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::PartSpec<Q, K>, 3> kParts{S(Q::A, 0U), S(Q::B, 0U), S(Q::C, 2U)};
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::ContextSpec<K, O>, 2> kContexts{X(K::Owner, false),
                                                                  X(K::Safety, true)};
};

static_assert(rt::IsValid<Table3>());

// Table3 with a part kind outside the enum at row 0 (a corrupt table image).
struct Table4 {
  using Part = Q;
  using Context = K;
  using Domain = O;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::size_t kRequesters = 1U;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::PartSpec<Q, K>, 3> kParts{
      S(Q::A, 0U, static_cast<rt::PartKind>(2U)), S(Q::B, 0U), S(Q::C, 0U)};
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::ContextSpec<K, O>, 2> kContexts{X(K::Owner, false),
                                                                  X(K::Safety, true)};
};

static_assert(rt::IsValid<Table4>());

} // namespace first

KB_TEST("hub: an owner context at row 0 is read; a Blocked part's root is its first unusable "
        "dependency") {
  using first::Q;
  using first::Table3;
  using Hub3 = rt::PresenceHub<Table3, first::O::Only>;
  rt::SnapshotCell<rt::ContextStatus<Table3>> owner{};
  Hub3 hub{Hub3::ContextCells{&owner, nullptr}, Hub3::DomainCells{nullptr}, kPolicy};
  rt::ContextStatus<Table3> s{};
  s.rows[0].presence = kb::Presence::Faulted;
  s.rows[1].presence = kb::Presence::Absent;
  s.rows[2].presence = kb::Presence::Blocked;
  s.safe.covered = {7U};
  owner.Publish(s);
  hub.Refresh(Ms(0U));
  KB_CHECK(hub.Entry(Q::A).presence == kb::Presence::Faulted);
  KB_CHECK(hub.Entry(Q::C).root == Q::A); // A and B are both unusable: the first one is named
  KB_CHECK(hub.SafeStatus(0U, 7U) == rt::SafeState::Safe);
  KB_CHECK(hub.SafeStatus(0U, 8U) ==
           rt::SafeState::Working); // the owner at row 0 has not covered it
  KB_CHECK_EQ(hub.Status().safe[0].covered, 7U);
}

// ADR-0041 point 2 (G4, G5): what a stop round reports to a requester in the other image.
namespace {

// An owner context's status as a SafeWorker publishes it: the worker mark set.
Status WorkerStatus() noexcept {
  Status s{};
  s.safe.worker = 1U;
  return s;
}

constexpr uint8_t kNoneByte = rt::kNone;

} // namespace

KB_TEST("G4: a safe round reports nothing late and no context or target (kNone, not 0)") {
  Board b{};
  Status s = WorkerStatus();
  s.safe.covered = {2U, 2U};
  b.owner.Publish(s);
  b.hub.Refresh(Ms(0U));
  const rt::SafeRound row = b.hub.SafeRow(0U);
  KB_CHECK(row.state == rt::SafeState::Safe);
  KB_CHECK_EQ(row.covered, 2U);
  KB_CHECK_EQ(row.overdue, 0U);
  KB_CHECK_EQ(row.first_context, kNoneByte);
  KB_CHECK_EQ(row.first_target, kNoneByte);
  KB_CHECK_EQ(kNoneByte, 0xFFU);
  KB_CHECK_EQ(sizeof(rt::SafeProgress<2U>), 16U);               // 4R + 8, no padding
  KB_CHECK_EQ(sizeof(rt::DomainStatus<Table>), sizeof(Domain)); // and a DomainStatus did not grow
  const rt::SafeRound none = b.hub.SafeRow(2U);                 // no such requester
  KB_CHECK(none.state == rt::SafeState::Working);
  KB_CHECK_EQ(none.first_context, kNoneByte);
  KB_CHECK_EQ(none.overdue, 0U);
}

KB_TEST("G4: overdue and the stuck target reach a peer through a DomainStatus round trip, and "
        "clear when the round closes") {
  using Hub1 = rt::PresenceHub<Table, Dom::D1>;
  Board b{};
  rt::SnapshotCell<Domain> published{};
  Hub1 peer_hub{Hub1::ContextCells{nullptr, nullptr, nullptr, nullptr},
                Hub1::DomainCells{&published, nullptr}, kPolicy};
  Status s = WorkerStatus();
  s.safe.working = true;
  s.safe.overdue = true;
  s.safe.first_target = 2U;
  b.owner.Publish(s);
  b.hub.Refresh(Ms(0U));
  published.Publish(b.hub.Status());
  peer_hub.Refresh(Ms(0U));
  rt::SafeRound row = peer_hub.PeerSafeRow(Dom::D0, 0U);
  KB_CHECK_EQ(row.overdue, 1U);
  KB_CHECK_EQ(row.first_context, static_cast<uint8_t>(Ctx::Owner0));
  KB_CHECK_EQ(row.first_target, 2U);
  KB_CHECK(peer_hub.PeerSafeRow(Dom::D0, 1U).overdue == 1U); // every requester's round waits
  // The round is open but not late yet: held back, not overdue.
  s.safe.overdue = false;
  b.owner.Publish(s);
  b.hub.Refresh(Ms(1U));
  KB_CHECK_EQ(b.hub.SafeRow(0U).overdue, 0U);
  KB_CHECK_EQ(b.hub.SafeRow(0U).first_target, 2U);
  // The round closes: everything clears.
  s.safe.working = false;
  s.safe.first_target = rt::kNone;
  s.safe.covered = {1U, 1U};
  b.owner.Publish(s);
  b.hub.Refresh(Ms(2U));
  published.Publish(b.hub.Status());
  peer_hub.Refresh(Ms(2U));
  row = peer_hub.PeerSafeRow(Dom::D0, 0U);
  KB_CHECK(row.state == rt::SafeState::Safe);
  KB_CHECK_EQ(row.overdue, 0U);
  KB_CHECK_EQ(row.first_context, kNoneByte);
  KB_CHECK_EQ(row.first_target, kNoneByte);
  KB_CHECK(peer_hub.PeerSafeStatus(Dom::D0, 0U, 1U) == rt::SafeState::Safe);
}

KB_TEST("G4: an Unconfirmed round names the context and the first unconfirmed target") {
  Board b{};
  Status s = WorkerStatus();
  s.safe.covered = {1U, 1U};
  s.safe.unconfirmed = 1U;
  s.safe.first_target = 1U;
  b.owner.Publish(s);
  b.hub.Refresh(Ms(0U));
  const rt::SafeRound row = b.hub.SafeRow(0U);
  KB_CHECK(row.state == rt::SafeState::Unconfirmed);
  KB_CHECK_EQ(row.overdue, 0U);
  KB_CHECK_EQ(row.first_context, static_cast<uint8_t>(Ctx::Owner0));
  KB_CHECK_EQ(row.first_target, 1U);
  KB_CHECK_EQ(b.hub.Status().safe[0].first_target, 1U); // Status() carries the same row
}

KB_TEST("G5: a context with no worker mark makes the round overdue at once; a silent one holds "
        "it back without a target") {
  Board b{};
  Status plain{}; // publishes a default SafeProgress: no SafeWorker steps this context
  b.owner.Publish(plain);
  b.hub.Refresh(Ms(0U));
  rt::SafeRound row = b.hub.SafeRow(1U);
  KB_CHECK_EQ(row.overdue, 1U);
  KB_CHECK_EQ(row.first_context, static_cast<uint8_t>(Ctx::Owner0));
  KB_CHECK_EQ(b.hub.ContextsWithoutWorker(), 1U);
  KB_CHECK(!rt::ExpectEveryOwnerContextHasWorker(b.hub));
  KB_CHECK_EQ(b.hub.Status().safe[1].overdue, 1U);
  b.owner.Publish(WorkerStatus()); // the worker is added
  b.hub.Refresh(Ms(1U));
  KB_CHECK_EQ(b.hub.SafeRow(1U).overdue, 0U);
  KB_CHECK_EQ(b.hub.ContextsWithoutWorker(), 0U);
  KB_CHECK(rt::ExpectEveryOwnerContextHasWorker(b.hub));
  Status last = WorkerStatus(); // its last copy names a target, then it goes silent
  last.safe.working = true;
  last.safe.first_target = 3U;
  b.owner.Publish(last);
  b.hub.Refresh(Ms(2U));
  KB_CHECK_EQ(b.hub.SafeRow(0U).first_target, 3U);
  b.hub.Refresh(Ms(300U)); // silent: Working, held back by that context, nothing known about it
  row = b.hub.SafeRow(0U);
  KB_CHECK(row.state == rt::SafeState::Working);
  KB_CHECK_EQ(row.overdue, 0U);
  KB_CHECK_EQ(row.first_context, static_cast<uint8_t>(Ctx::Owner0));
  KB_CHECK_EQ(row.first_target, kNoneByte);
}

KB_TEST("G4: PeerSafeRow: own domain, a silent peer, no such domain, no such requester") {
  Board b{};
  Status s = WorkerStatus();
  s.safe.working = true;
  s.safe.overdue = true;
  s.safe.first_target = 0U;
  b.owner.Publish(s);
  Domain d{};
  d.safe[1].covered = 4U;
  d.safe[1].state = rt::SafeState::Unconfirmed;
  d.safe[1].overdue = 1U;
  d.safe[1].first_context = 3U;
  d.safe[1].first_target = 5U;
  KB_CHECK_EQ(b.hub.PeerSafeRow(Dom::D1, 1U).covered, 0U); // never heard
  KB_CHECK(b.hub.PeerSafeRow(Dom::D1, 1U).state == rt::SafeState::Working);
  KB_CHECK_EQ(b.hub.PeerSafeRow(Dom::D1, 1U).first_context, kNoneByte);
  b.peer.Publish(d);
  b.hub.Refresh(Ms(0U));
  const rt::SafeRound peer = b.hub.PeerSafeRow(Dom::D1, 1U);
  KB_CHECK_EQ(peer.covered, 4U);
  KB_CHECK(peer.state == rt::SafeState::Unconfirmed);
  KB_CHECK_EQ(peer.overdue, 1U);
  KB_CHECK_EQ(peer.first_context, 3U);
  KB_CHECK_EQ(peer.first_target, 5U);
  KB_CHECK_EQ(b.hub.PeerSafeRow(Dom::D1, 2U).first_context, kNoneByte); // no such requester
  KB_CHECK_EQ(b.hub.PeerSafeRow(Dom::D1, 2U).overdue, 0U);
  KB_CHECK_EQ(b.hub.PeerSafeRow(kb_test::Rt(static_cast<Dom>(2U)), 1U).overdue,
              0U);                                         // no such domain
  KB_CHECK_EQ(b.hub.PeerSafeRow(Dom::D0, 0U).overdue, 1U); // its own: SafeRow()
  KB_CHECK_EQ(b.hub.PeerSafeRow(Dom::D0, 0U).first_context, static_cast<uint8_t>(Ctx::Owner0));
  b.hub.Refresh(Ms(300U)); // the peer went silent
  KB_CHECK_EQ(b.hub.PeerSafeRow(Dom::D1, 1U).overdue, 0U);
  KB_CHECK_EQ(b.hub.PeerSafeRow(Dom::D1, 1U).covered, 0U);
}

KB_TEST("G4: with two owner contexts held back, the lowest context and its target are named") {
  using other::Table2;
  using Hub2 = rt::PresenceHub<Table2, other::Only::Board>;
  rt::SnapshotCell<rt::ContextStatus<Table2>> pump{};
  rt::SnapshotCell<rt::ContextStatus<Table2>> valve{};
  Hub2 hub{Hub2::ContextCells{nullptr, &pump, &valve}, Hub2::DomainCells{nullptr}, kPolicy};
  rt::ContextStatus<Table2> p{};
  p.safe.worker = 1U;
  p.safe.working = true;
  p.safe.first_target = 4U;
  rt::ContextStatus<Table2> v{};
  v.safe.worker = 1U;
  v.safe.working = true;
  v.safe.overdue = true;
  v.safe.first_target = 1U;
  pump.Publish(p);
  valve.Publish(v);
  hub.Refresh(Ms(0U));
  rt::SafeRound row = hub.SafeRow(2U);
  KB_CHECK_EQ(row.first_context, 1U); // the pump task, row 1: the lowest, not the late one
  KB_CHECK_EQ(row.first_target, 4U);
  KB_CHECK_EQ(row.overdue, 1U); // the valve task is late
  p.safe.working = false;       // the pump task is done: the valve task is the one that is stuck
  pump.Publish(p);
  hub.Refresh(Ms(1U));
  row = hub.SafeRow(2U);
  KB_CHECK_EQ(row.first_context, 2U);
  KB_CHECK_EQ(row.first_target, 1U);
  KB_CHECK_EQ(hub.Status().safe[2].first_context, 2U);
}

// ADR-0041 point 2: a context index travels in a byte with kNone free, so a table has at most 254
// contexts. A table of exactly 254 is accepted (the compile-fail test compile_fail/
// hub_too_many_contexts.cpp has 255).
namespace big {

enum class P : uint8_t { Only };
enum class C : uint8_t {};
enum class D : uint8_t { Only };

template <std::size_t N>
constexpr std::array<rt::ContextSpec<C, D>, N> MakeContexts() noexcept {
  std::array<rt::ContextSpec<C, D>, N> out{};
  for (std::size_t i = 0U; i < N; ++i) {
    out[i].context = static_cast<C>(i);
    out[i].domain = D::Only;
    out[i].safety = (i == 0U);
  }
  return out;
}

template <std::size_t N>
struct BigTable {
  using Part = P;
  using Context = C;
  using Domain = D;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::size_t kRequesters = 1U;
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::PartSpec<P, C>, 1> kParts{[]() constexpr {
    rt::PartSpec<P, C> s{};
    s.part = P::Only;
    s.owner = C{};
    s.fatal = true;
    return s;
  }()};
  // cppcheck-suppress unusedStructMember ; read through the template parameter
  static constexpr std::array<rt::ContextSpec<C, D>, N> kContexts = MakeContexts<N>();
};

} // namespace big

KB_TEST("G4: a hub over a table of 254 contexts is accepted, and its last context is named") {
  using Table254 = big::BigTable<254U>;
  using Hub254 = rt::PresenceHub<Table254, big::D::Only>;
  static_assert(rt::IsValid<Table254>());
  std::array<rt::SnapshotCell<rt::ContextStatus<Table254>>, 254U> cells{};
  Hub254::ContextCells readers{};
  rt::ContextStatus<Table254> s{};
  s.safe.worker = 1U;
  for (std::size_t c = 1U; c < 254U; ++c) {
    readers[c] = &cells[c];
    cells[c].Publish(s); // a worker, no round open
  }
  Hub254 hub{readers, Hub254::DomainCells{nullptr}, kPolicy};
  hub.Refresh(Ms(0U));
  KB_CHECK_EQ(hub.SafeRow(0U).first_context, kNoneByte);
  s.safe.working = true;
  s.safe.first_target = 7U;
  cells[253U].Publish(s);
  hub.Refresh(Ms(1U));
  KB_CHECK_EQ(hub.SafeRow(0U).first_context, 253U); // the last row a byte can name below kNone
  KB_CHECK_EQ(hub.SafeRow(0U).first_target, 7U);
  KB_CHECK_EQ(hub.ContextsWithoutWorker(), 0U);
}

KB_TEST("G4: an owner context at row 0 is named as context 0") {
  using first::Table3;
  using Hub3 = rt::PresenceHub<Table3, first::O::Only>;
  rt::SnapshotCell<rt::ContextStatus<Table3>> owner{};
  Hub3 hub{Hub3::ContextCells{&owner, nullptr}, Hub3::DomainCells{nullptr}, kPolicy};
  rt::ContextStatus<Table3> s{};
  s.safe.worker = 1U;
  s.safe.working = true;
  s.safe.first_target = 3U;
  owner.Publish(s);
  hub.Refresh(Ms(0U));
  KB_CHECK_EQ(hub.SafeRow(0U).first_context, 0U);
  KB_CHECK_EQ(hub.SafeRow(0U).first_target, 3U);
  KB_CHECK_EQ(hub.ContextsWithoutWorker(), 0U);
  owner.Publish(rt::ContextStatus<Table3>{}); // no worker mark
  hub.Refresh(Ms(1U));
  KB_CHECK_EQ(hub.ContextsWithoutWorker(), 1U);
  KB_CHECK_EQ(hub.SafeRow(0U).overdue, 1U);
}

KB_TEST("G4: a silent context is named before a lower context that left a target unconfirmed "
        "only when the state is Working; the unconfirmed one is named when the state is not") {
  using other::Table2;
  using Hub2 = rt::PresenceHub<Table2, other::Only::Board>;
  rt::SnapshotCell<rt::ContextStatus<Table2>> pump{};
  rt::SnapshotCell<rt::ContextStatus<Table2>> valve{};
  Hub2 hub{Hub2::ContextCells{nullptr, &pump, &valve}, Hub2::DomainCells{nullptr}, kPolicy};
  rt::ContextStatus<Table2> p{};
  p.safe.worker = 1U;
  p.safe.covered = {0U, 0U, 1U};
  p.safe.unconfirmed = 1U;
  p.safe.first_target = 2U;
  pump.Publish(p);
  hub.Refresh(Ms(0U)); // the valve context was never heard: the state is Working
  rt::SafeRound row = hub.SafeRow(2U);
  KB_CHECK(row.state == rt::SafeState::Working);
  KB_CHECK_EQ(row.first_context, 2U); // the silent valve task, not the pump task
  KB_CHECK_EQ(row.first_target, kNoneByte);
  rt::ContextStatus<Table2> v{};
  v.safe.worker = 1U;
  v.safe.covered = {0U, 0U, 1U};
  valve.Publish(v);
  hub.Refresh(Ms(1U)); // both heard: Unconfirmed, named by the pump task
  row = hub.SafeRow(2U);
  KB_CHECK(row.state == rt::SafeState::Unconfirmed);
  KB_CHECK_EQ(row.first_context, 1U);
  KB_CHECK_EQ(row.first_target, 2U);
}

KB_TEST("G9: a context's age grows while it is silent and resets when its sequence moves") {
  Board b{};
  b.hub.Refresh(Ms(5U));
  rt::Freshness f = b.hub.ContextFreshness(Ctx::Owner0); // never heard
  KB_CHECK(f.quality == kb::Quality::NotYet);
  KB_CHECK_EQ(f.age_us, rt::kNoAge);
  b.owner.Publish(Status{});
  b.hub.Refresh(Ms(10U));
  b.owner.Publish(Status{});
  b.hub.Refresh(Ms(20U)); // the second publish: alive
  f = b.hub.ContextFreshness(Ctx::Owner0);
  KB_CHECK(f.quality == kb::Quality::Ok);
  KB_CHECK_EQ(f.age_us, 0U);
  b.hub.Refresh(Ms(50U)); // silent for 30 ms
  f = b.hub.ContextFreshness(Ctx::Owner0);
  KB_CHECK(f.quality == kb::Quality::Ok);
  KB_CHECK_EQ(f.age_us, 30000U);
  b.hub.Refresh(Ms(80U)); // 60 ms: late
  f = b.hub.ContextFreshness(Ctx::Owner0);
  KB_CHECK(f.quality == kb::Quality::Stale);
  KB_CHECK_EQ(f.age_us, 60000U);
  b.owner.Publish(Status{});
  b.hub.Refresh(Ms(90U)); // moved again: the age starts over
  f = b.hub.ContextFreshness(Ctx::Owner0);
  KB_CHECK(f.quality == kb::Quality::Ok);
  KB_CHECK_EQ(f.age_us, 0U);
  b.hub.Refresh(Ms(90U + 200U));
  f = b.hub.ContextFreshness(Ctx::Owner0);
  KB_CHECK(f.quality == kb::Quality::Failed);
  KB_CHECK_EQ(f.age_us, 200000U);
}

KB_TEST("G9: a peer reads Failed past the policy, with its age; the age is as of the last "
        "Refresh") {
  Board b{};
  b.peer.Publish(Domain{});
  b.hub.Refresh(Ms(100U));
  b.peer.Publish(Domain{});
  b.hub.Refresh(Ms(110U));
  rt::Freshness f = b.hub.PeerFreshness(Dom::D1);
  KB_CHECK(f.quality == kb::Quality::Ok);
  KB_CHECK_EQ(f.age_us, 0U);
  b.hub.Refresh(Ms(110U + 199U));
  f = b.hub.PeerFreshness(Dom::D1);
  KB_CHECK(f.quality == kb::Quality::Stale);
  KB_CHECK_EQ(f.age_us, 199000U);
  b.hub.Refresh(Ms(110U + 200U));
  f = b.hub.PeerFreshness(Dom::D1);
  KB_CHECK(f.quality == kb::Quality::Failed);
  KB_CHECK_EQ(f.age_us, 200000U);
  // The same cell as the hub reads for the part: the parts read Timeout at the same instant.
  KB_CHECK(b.hub.Entry(Part::Remote).cause == kb::Status::Timeout);
}

KB_TEST("G9: peer and context readers are not swapped; this domain has no peer cell") {
  Board b{};
  b.owner.Publish(Status{});
  b.hub.Refresh(Ms(0U));
  b.hub.Refresh(Ms(40U)); // owner heard at 0; the peer never
  KB_CHECK_EQ(b.hub.ContextFreshness(Ctx::Owner0).age_us, 40000U);
  KB_CHECK(b.hub.PeerFreshness(Dom::D1).quality == kb::Quality::NotYet);
  KB_CHECK(b.hub.PeerFreshness(Dom::D0).quality == kb::Quality::NotYet); // our own: no cell here
  b.peer.Publish(Domain{});
  b.hub.Refresh(Ms(60U));
  KB_CHECK_EQ(b.hub.PeerFreshness(Dom::D1).age_us, 0U);
  KB_CHECK_EQ(b.hub.ContextFreshness(Ctx::Owner0).age_us, 60000U);
  KB_CHECK(b.hub.ContextFreshness(Ctx::Safety0).quality == kb::Quality::NotYet); // null cell
}

KB_TEST("G9: a value outside the table reads Failed with no age") {
  Board b{};
  b.owner.Publish(Status{});
  b.peer.Publish(Domain{});
  b.hub.Refresh(Ms(1U));
  const rt::Freshness peer = b.hub.PeerFreshness(static_cast<Dom>(2U));
  KB_CHECK(peer.quality == kb::Quality::Failed);
  KB_CHECK_EQ(peer.age_us, rt::kNoAge);
  const rt::Freshness ctx = b.hub.ContextFreshness(static_cast<Ctx>(4U));
  KB_CHECK(ctx.quality == kb::Quality::Failed);
  KB_CHECK_EQ(ctx.age_us, rt::kNoAge);
}

namespace {

rt::PartRow RowWith(kb::Presence presence) noexcept {
  rt::PartRow r{};
  r.presence = presence;
  return r;
}

// D0's plant parts are Bus, Chip and Spare (not fitted); Sensor is the feature. The owner publishes
// these four rows; the result is the hub's Readiness().
rt::ReadyState ReadinessWith(kb::Presence bus, kb::Presence chip, kb::Presence spare,
                             kb::Presence sensor) noexcept {
  Board b{};
  Status s{};
  s.rows[Row(Part::Bus)] = RowWith(bus);
  s.rows[Row(Part::Chip)] = RowWith(chip);
  s.rows[Row(Part::Spare)] = RowWith(spare);
  s.rows[Row(Part::Sensor)] = RowWith(sensor);
  b.owner.Publish(s);
  b.hub.Refresh(Ms(1U));
  return b.hub.Readiness();
}

} // namespace

KB_TEST("G6: Readiness is Starting while a plant part probes or is blocked, and before any cell") {
  using kb::Presence;
  Board b{};
  b.hub.Refresh(Ms(0U));
  KB_CHECK(b.hub.Readiness() == rt::ReadyState::Starting); // the owner was never heard: Probing
  KB_CHECK(ReadinessWith(Presence::Probing, Presence::Ok, Presence::NotFitted, Presence::Ok) ==
           rt::ReadyState::Starting);
  KB_CHECK(ReadinessWith(Presence::Ok, Presence::Blocked, Presence::NotFitted, Presence::Ok) ==
           rt::ReadyState::Starting);
  // Starting wins over a part that already failed.
  KB_CHECK(ReadinessWith(Presence::Faulted, Presence::Blocked, Presence::NotFitted, Presence::Ok) ==
           rt::ReadyState::Starting);
}

KB_TEST("G6: Readiness is Ready when every fitted plant part is Ok; a NotFitted part is skipped") {
  using kb::Presence;
  KB_CHECK(ReadinessWith(Presence::Ok, Presence::Ok, Presence::NotFitted, Presence::Ok) ==
           rt::ReadyState::Ready);
}

KB_TEST("G6: Readiness is Degraded when no plant part starts and one is not Ok") {
  using kb::Presence;
  KB_CHECK(ReadinessWith(Presence::Ok, Presence::Degraded, Presence::NotFitted, Presence::Ok) ==
           rt::ReadyState::Degraded);
  KB_CHECK(ReadinessWith(Presence::Absent, Presence::Ok, Presence::NotFitted, Presence::Ok) ==
           rt::ReadyState::Degraded);
  KB_CHECK(ReadinessWith(Presence::Ok, Presence::Faulted, Presence::NotFitted, Presence::Ok) ==
           rt::ReadyState::Degraded);
}

KB_TEST("G6: a feature part in any presence never changes Readiness") {
  using kb::Presence;
  for (const Presence feature :
       {Presence::NotFitted, Presence::Probing, Presence::Ok, Presence::Degraded, Presence::Absent,
        Presence::Faulted, Presence::Blocked}) {
    KB_CHECK(ReadinessWith(Presence::Ok, Presence::Ok, Presence::NotFitted, feature) ==
             rt::ReadyState::Ready);
    KB_CHECK(ReadinessWith(Presence::Ok, Presence::Absent, Presence::NotFitted, feature) ==
             rt::ReadyState::Degraded);
    KB_CHECK(ReadinessWith(Presence::Probing, Presence::Ok, Presence::NotFitted, feature) ==
             rt::ReadyState::Starting);
  }
}

KB_TEST("G6: Readiness counts this domain's plant parts only; a peer's part is not read") {
  using kb::Presence;
  Board b{};
  Status s{};
  s.rows[Row(Part::Bus)] = RowWith(Presence::Ok);
  s.rows[Row(Part::Chip)] = RowWith(Presence::Ok);
  b.owner.Publish(s);
  b.hub.Refresh(Ms(1U)); // D1 never published: its Remote part reads Probing
  KB_CHECK(b.hub.Entry(Part::Remote).presence == Presence::Probing);
  KB_CHECK(b.hub.Readiness() == rt::ReadyState::Ready);
}

KB_TEST("G6: Readiness reads the plant part at row 0") {
  using first::Table3;
  using Hub3 = rt::PresenceHub<Table3, first::O::Only>;
  rt::SnapshotCell<rt::ContextStatus<Table3>> owner{};
  Hub3 hub{Hub3::ContextCells{&owner, nullptr}, Hub3::DomainCells{nullptr}, kPolicy};
  rt::ContextStatus<Table3> s{};
  s.rows[0].presence = kb::Presence::Faulted;
  s.rows[1].presence = kb::Presence::Ok;
  s.rows[2].presence = kb::Presence::Ok;
  owner.Publish(s);
  hub.Refresh(Ms(0U));
  KB_CHECK(hub.Readiness() == rt::ReadyState::Degraded);
}

KB_TEST("G6: a part kind outside the enum counts as a plant part, the safe reading") {
  using first::Table4;
  using Hub4 = rt::PresenceHub<Table4, first::O::Only>;
  rt::SnapshotCell<rt::ContextStatus<Table4>> owner{};
  Hub4 hub{Hub4::ContextCells{&owner, nullptr}, Hub4::DomainCells{nullptr}, kPolicy};
  rt::ContextStatus<Table4> s{};
  s.rows[0].presence = kb::Presence::Faulted;
  s.rows[1].presence = kb::Presence::Ok;
  s.rows[2].presence = kb::Presence::Ok;
  owner.Publish(s);
  hub.Refresh(Ms(0U));
  KB_CHECK(hub.Readiness() == rt::ReadyState::Degraded);
}
