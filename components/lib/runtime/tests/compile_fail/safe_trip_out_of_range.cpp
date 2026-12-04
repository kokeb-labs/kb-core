// A requester index at or above R is caught at compile time.
//
// EXPECT: requester index must be below R
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/runtime/safe_line.hpp"

kb::Outcome Trip(kb::runtime::SafeLineCell<2U>& cell) {
  kb::runtime::SafeLine<2U, 2U> line{cell};
  return line.Trip();
}
