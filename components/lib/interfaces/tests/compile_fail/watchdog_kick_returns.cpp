// The watchdog contract fixes every member's shape: an Arm() that reports through a bool instead
// of kb::Status does not satisfy it.
//
// EXPECT: (static assertion failed|static_assert|constraints not satisfied)
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/interfaces/watchdog.hpp"

struct BoolDog {
  bool Arm(kb::Milliseconds window) noexcept {
    return window.Count() != 0U;
  }
  void Kick() noexcept {}
  kb::utils::ResetReason ResetCause() const noexcept {
    return kb::utils::ResetReason::Unknown;
  }
};
static_assert(kb::iface::Watchdog<BoolDog>, "must fail: Arm returns bool");
