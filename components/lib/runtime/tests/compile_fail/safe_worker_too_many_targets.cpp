// A context has at most 254 targets: a target index travels in a byte with kNone free (ADR-0041
// point 2).
//
// EXPECT: a context has at most 254 targets
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The kb-core authors
#include "kb/runtime/safe_worker.hpp"

kb::runtime::SafeWorker<2U, 255U>* Make(const kb::runtime::SafeLineCell<2U>& cell,
                                        kb::runtime::Authority& authority) {
  static kb::runtime::SafeWorker<2U, 255U> worker{cell, authority, 50U};
  return &worker;
}
