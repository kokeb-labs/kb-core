// Asking a safe worker for a target it does not have is caught at compile time (review 2 m6).
//
// EXPECT: no such target
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/runtime/safe_worker.hpp"

kb::runtime::TargetState Third(const kb::runtime::SafeLineCell<1U>& cell,
                               kb::runtime::Authority& drive) {
  const kb::runtime::SafeWorker<1U, 2U> worker{cell, drive, 10U};
  return worker.State<2U>();
}
