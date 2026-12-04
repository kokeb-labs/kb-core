// The platform contract of ADR-0037 (watchdog.hpp): conformance of the host fake and of
// WatchdogRef, and the behaviour the contract promises, exercised through the reference.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include <cstdint>

#include "kb/interfaces/host/host.hpp"
#include "kb/interfaces/interfaces.hpp"
#include "kb_test.hpp"

namespace h = kb::iface::host;
namespace i = kb::iface;
using kb::Status;

namespace {
static_assert(!i::Watchdog<int>);
static_assert(i::Watchdog<h::FakeWatchdog>);
} // namespace

KB_TEST("watchdog: arm rules, kicks, expiry on the attached clock, reset cause, through the "
        "reference") {
  h::FakeClock clock{};
  h::FakeWatchdog dog{};
  dog.Attach(&clock);
  dog.SetMaxWindow(kb::Milliseconds{1000U});
  dog.SetResetCause(kb::utils::ResetReason::Watchdog);
  i::WatchdogRef ref{dog};
  KB_CHECK(ref.Context() == &dog);
  KB_CHECK(ref.ResetCause() == kb::utils::ResetReason::Watchdog);
  KB_CHECK_EQ(ref.Arm(kb::Milliseconds{0U}), Status::InvalidArgument);
  KB_CHECK_EQ(ref.Arm(kb::Milliseconds{kb_test::Rt(1001U)}), Status::InvalidArgument);
  KB_CHECK(!dog.Armed());
  KB_CHECK(!dog.Expired(kb::Instant{5000000U}));
  KB_CHECK_EQ(ref.Arm(kb::Milliseconds{100U}), Status::Ok);
  KB_CHECK_EQ(ref.Arm(kb::Milliseconds{100U}), Status::Ok);
  KB_CHECK_EQ(ref.Arm(kb::Milliseconds{200U}), Status::AlreadyStarted);
  KB_CHECK(dog.Window() == kb::Milliseconds{100U});
  clock.Advance(99999U);
  KB_CHECK(!dog.Expired(clock.Now()));
  ref.Kick();
  KB_CHECK_EQ(dog.Kicks(), 1U);
  clock.Advance(99999U);
  KB_CHECK(!dog.Expired(clock.Now()));
  clock.Advance(1U);
  KB_CHECK(dog.Expired(clock.Now()));
}

KB_TEST("watchdog: without a clock every kick is stamped at instant 0") {
  h::FakeWatchdog dog{};
  KB_CHECK_EQ(dog.Arm(kb::Milliseconds{1U}), Status::Ok);
  dog.Kick();
  KB_CHECK(!dog.Expired(kb::Instant{999U}));
  KB_CHECK(dog.Expired(kb::Instant{1000U}));
  KB_CHECK(dog.ResetCause() == kb::utils::ResetReason::PowerOn);
}
