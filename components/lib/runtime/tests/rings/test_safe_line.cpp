// SafeLine (safe_line.hpp) and Authority (authority.hpp): a trip is never refused, even when the
// command ring is full (B1); a trip returns Pending{round} and has a visible completion, combined
// over the owner contexts (M3); a revoked authority stays revoked until the owner grants the epoch
// it saw (M2).
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <array>
#include <cstdint>

#include "kb/runtime/authority.hpp"
#include "kb/runtime/request_ring.hpp"
#include "kb/runtime/safe_line.hpp"
#include "kb_test.hpp"

namespace rt = kb::runtime;

namespace {

constexpr std::size_t kButton = 0U;
constexpr std::size_t kPeer = 1U;

using Cell = rt::SafeLineCell<2U>;
using Progress = rt::SafeProgress<2U>;

struct Cmd {
  // cppcheck-suppress unusedStructMember ; a placeholder payload: the tests check the ring, not the
  // request
  uint32_t op{0U};
};

// An owner context that finished a round covering `counts`, with `unconfirmed` targets left.
Progress Finished(const std::array<uint32_t, 2U>& counts, uint16_t unconfirmed) noexcept {
  Progress p{};
  p.covered = counts;
  p.unconfirmed = unconfirmed;
  return p;
}

} // namespace

KB_TEST("B1: a trip is taken while the command ring is full, every time") {
  rt::RingCell<Cmd, Cmd, 2U> ring{};
  rt::RingConsumer<Cmd, Cmd, 2U> owner{ring};
  owner.Attach();
  rt::RingProducer<Cmd, Cmd, 2U> app{ring};
  app.Attach();
  static_cast<void>(app.Post(Cmd{}));
  static_cast<void>(app.Post(Cmd{}));
  KB_CHECK(app.Post(Cmd{}).Code() == kb::Status::Full); // the old stop shared this queue
  Cell cell{};
  rt::SafeLine<2U, kButton> line{cell};
  for (uint32_t i = 1U; i <= 100U; ++i) {
    const kb::Outcome o = line.Trip();
    KB_CHECK(o.Kind() == kb::OutcomeKind::Pending);
    KB_CHECK_EQ(o.Ticket(), i);
  }
  KB_CHECK_EQ(rt::Load(cell.requested[kButton], std::memory_order_relaxed), 100U);
  KB_CHECK_EQ(rt::Load(cell.requested[kPeer], std::memory_order_relaxed), 0U);
}

KB_TEST("safe line: a trip watch sees each requester's trip once") {
  Cell cell{};
  rt::SafeLine<2U, kPeer> peer{cell};
  rt::SafeTripWatch<2U> watch{cell};
  KB_CHECK(!watch.Poll());
  static_cast<void>(peer.Trip());
  KB_CHECK(watch.Poll());
  KB_CHECK_EQ(watch.Seen()[kPeer], 1U);
  KB_CHECK_EQ(watch.Seen()[kButton], 0U);
  KB_CHECK(!watch.Poll()); // seen once
}

KB_TEST("M3: one context's progress reads Working until it covers the round") {
  const Progress none{};
  KB_CHECK(rt::SafeStateOf(none, kButton, 1U) == rt::SafeState::Working);
  KB_CHECK(rt::SafeStateOf(Finished({1U, 0U}, 0U), kButton, 1U) == rt::SafeState::Safe);
  KB_CHECK(rt::SafeStateOf(Finished({1U, 0U}, 0U), kButton, 2U) == rt::SafeState::Working);
  KB_CHECK(rt::SafeStateOf(Finished({3U, 0U}, 0U), kButton, 2U) == rt::SafeState::Safe);
  KB_CHECK(rt::SafeStateOf(Finished({1U, 0U}, 2U), kButton, 1U) == rt::SafeState::Unconfirmed);
  KB_CHECK(rt::SafeStateOf(Finished({1U, 0U}, 0U), kPeer, 1U) == rt::SafeState::Working);
  KB_CHECK(rt::SafeStateOf(Finished({1U, 1U}, 0U), 7U, 1U) == rt::SafeState::Working);
  KB_CHECK(rt::SafeStateOf(Finished({1U, 1U}, 0U), 2U, 1U) == rt::SafeState::Working); // R itself
}

// SafeState travels in DomainStatus cells between images: its values are part of the layout.
static_assert(static_cast<uint8_t>(rt::SafeState::Working) == 0U);
static_assert(static_cast<uint8_t>(rt::SafeState::Safe) == 1U);
static_assert(static_cast<uint8_t>(rt::SafeState::Unconfirmed) == 2U);

KB_TEST("M3: a round covers across the 2^32 wrap of the trip count") {
  KB_CHECK(rt::SafeStateOf(Finished({1U, 0U}, 0U), kButton, 0xFFFFFFFFU) == rt::SafeState::Safe);
  KB_CHECK(rt::SafeStateOf(Finished({0xFFFFFFFFU, 0U}, 0U), kButton, 1U) == rt::SafeState::Working);
}

KB_TEST("M3: combined over contexts, Working wins, then Unconfirmed") {
  using S = rt::SafeState;
  KB_CHECK(rt::CombineSafe(S::Safe, S::Safe) == S::Safe);
  KB_CHECK(rt::CombineSafe(S::Safe, S::Unconfirmed) == S::Unconfirmed);
  KB_CHECK(rt::CombineSafe(S::Unconfirmed, S::Working) == S::Working);
  KB_CHECK(rt::CombineSafe(S::Working, S::Safe) == S::Working);
}

KB_TEST("M2: a revoke holds until the owner grants the epoch it saw; drive of an old grant fails") {
  rt::Authority drive{};
  KB_CHECK(!drive.Granted());
  KB_CHECK(drive.Grant(0U).IsDoneOk());
  const uint32_t granted_at = drive.Epoch();
  KB_CHECK(drive.Valid(granted_at));
  KB_CHECK(drive.Grant(granted_at).Code() == kb::Status::AlreadyStarted);
  drive.Revoke();
  KB_CHECK(!drive.Valid(granted_at)); // a command of the old grant must not drive
  const uint32_t seen = drive.Epoch();
  KB_CHECK(seen != granted_at);
  drive.Revoke(); // a second trip lands before the operator's reset is granted
  const kb::Outcome stale = drive.Grant(seen);
  KB_CHECK(stale.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(stale.Code() == kb::Status::NotPermitted); // a refusal by policy, not a bad argument
  KB_CHECK(!drive.Granted());
  KB_CHECK(drive.Grant(drive.Epoch()).IsDoneOk());
  KB_CHECK(drive.Valid(drive.Epoch()));
}

KB_TEST("authority: Revoke from a revoked state still moves the epoch") {
  rt::Authority a{};
  const uint32_t e0 = a.Epoch();
  a.Revoke();
  a.Revoke();
  KB_CHECK_EQ(a.Epoch(), e0 + 2U);
  KB_CHECK(!a.Granted());
}

KB_TEST("authority: an epoch differing only in bit 29 is another epoch (the epoch has 30 bits)") {
  rt::Authority a{};
  a.Revoke();
  const uint32_t seen = a.Epoch();
  KB_CHECK(a.Grant(seen + (1U << 29U)).Code() == kb::Status::NotPermitted);
  KB_CHECK(!a.Granted());
  KB_CHECK(a.Grant(seen).IsDoneOk());
  KB_CHECK(!a.Valid(seen + (1U << 29U)));
  KB_CHECK(a.Valid(seen + (1U << 30U))); // the documented 30-bit wrap
}

KB_TEST("review 2 B3: a hold revokes, survives a revoke and refuses grants until it is released") {
  rt::Authority a{};
  KB_REQUIRE(a.Grant(0U).IsDoneOk());
  const uint32_t granted_at = a.Epoch();
  a.Hold();
  KB_CHECK(!a.Valid(granted_at));
  KB_CHECK(!a.Granted());
  KB_CHECK(a.Held());
  KB_CHECK_EQ(a.Epoch(), granted_at + 1U);
  a.Revoke(); // a stage-1 revoke during the stop keeps the hold
  KB_CHECK(a.Held());
  KB_CHECK_EQ(a.Epoch(), granted_at + 2U);
  const kb::Outcome held = a.Grant(a.Epoch());
  KB_CHECK(held.Kind() == kb::OutcomeKind::Refused);
  KB_CHECK(held.Code() == kb::Status::NotPermitted);
  a.Release();
  KB_CHECK(!a.Held());
  KB_CHECK_EQ(a.Epoch(), granted_at + 2U); // a release moves no epoch
  KB_CHECK(!a.Granted());                  // and grants nothing
  KB_CHECK(a.Grant(a.Epoch()).IsDoneOk());
  KB_CHECK(a.Valid(a.Epoch()));
  a.Revoke();
  KB_CHECK(!a.Held()); // a plain revoke never holds
}
